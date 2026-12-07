/* -*- indent-tabs-mode: nil -*- */
/*
    QoreSocket.cpp

    Socket Class for IPv4, IPv6 and UNIX domain sockets with SSL support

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

// FIXME: change int to size_t where applicable! (ex: int rc = recv())

#ifdef __APPLE__
#include <dlfcn.h>
#endif
#include <zlib.h>
#include <cerrno>
#include <cctype>
#include <climits>
#include <algorithm>
#include <typeinfo>
#include <thread>
#include <string_view>
#include <atomic>
#include <limits>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <new>
#include <sstream>
#include <qore/Qore.h>
#include <qore/QoreSocket.h>
#include <qore/QoreSocketObject.h>
#include <qore/QoreSSLCertificate.h>
#include "qore/intern/QoreOpenSSLErrorScope.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include <qore/Transform.h>

#include "qore/intern/qore_program_private.h"
#include "qore/intern/QC_Socket.h"
#include "qore/intern/QoreNetInternal.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/AsyncIoControllerPriv.h"
#include "qore/intern/SocketRecvHttpLinePollOperation.h"
#include "qore/intern/SocketPollEventsOps.h"
#include "qore/intern/HttpFastRoutes.h"
#include "qore/intern/FastRouteGuard.h"
#include "qore/intern/HttpFastRequest.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/FileInputStream.h"
#include "qore/intern/FileOutputStream.h"
#include "qore/intern/QorePollCompat.h"
#include "qore/intern/QC_Queue.h"
#include "qore/intern/QoreAsyncIoLogger.h"
#include "qore/intern/QoreEventNotifier.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/SocketSyncPoll.h"
#include "qore/intern/AsyncCompletionAction.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/CompressionTransforms.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/QoreHttpBodyCharset.h"
#include "qore/intern/QoreHttpHeaderPairs.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QC_SocketPollOperationBase.h"

#include <ares.h>
#ifndef _Q_WINDOWS
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#endif
#ifdef DARWIN
// the socket table of the system, as netstat reads it, for the port checks of qore_socket_bind_unshadowed() and
// qore_socket_listen_unshadowed()
#include <sys/socketvar.h>
#include <sys/sysctl.h>
#include <netinet/in_pcb.h>
#include <netinet/tcp_var.h>
#include <netinet/tcp_fsm.h>
#include <libproc.h>
#include <unordered_set>
#endif

// maximum number of non-blocking network operations before returning
constexpr unsigned max_nonblock_ops = 32;

static std::atomic<uint64_t> qore_socket_sync_exec_seq{0};

// formats a single header value as for HTTP/1.x messages (see qore_socket_private::do_header()); returns false if
// the value has a type that is not sent
static bool qore_get_http_header_value(const QoreValue& v, std::string& out) {
    QoreString str;
    switch (v.getType()) {
        case NT_STRING: {
            // a string can be held in inline short string storage, which has no QoreStringNode
            QoreStringDataHelper data(v);
            out.assign(data.c_str(), data.size());
            return true;
        }
        case NT_INT:
            str.sprintf(QLLD, v.getAsBigInt());
            break;
        case NT_FLOAT:
            q_concat_float_printf(str, "%f", v.getAsFloat());
            // issue 1556: external modules that call setlocale() can change the decimal point character
            q_fix_decimal(&str, 0);
            break;
        case NT_NUMBER:
            v.get<const QoreNumberNode>()->toString(str);
            break;
        case NT_BOOLEAN:
            str.sprintf("%d", (int)v.getAsBool());
            break;
        default:
            return false;
    }
    out.assign(str.c_str(), str.size());
    return true;
}

static void qore_append_http_header(const char* key, QoreValue value, qore_http_header_pairs_t& out,
        bool strings_only = false) {
    auto append = [&](QoreValue v) {
        if (strings_only) {
            if (v.getType() == NT_STRING) {
                // Protocol controls are passed to nghttp2 as C strings.
                out.emplace_back(key, QoreStringDataHelper(v).c_str());
            }
            return;
        }
        std::string field;
        if (qore_get_http_header_value(v, field)) {
            out.emplace_back(key, std::move(field));
        }
    };
    if (value.getType() == NT_LIST) {
        ConstListIterator li(value.get<const QoreListNode>());
        while (li.next()) {
            append(li.getValue());
        }
    } else {
        append(value);
    }
}

void qore_get_http_header_pairs(const QoreHashNode* headers, qore_http_header_pairs_t& out) {
    if (headers) {
        ConstHashIterator hi(headers);
        while (hi.next()) {
            qore_append_http_header(hi.getKey(), hi.get(), out);
        }
    }
}

int qore_get_http2_request_headers(const QoreHashNode* headers, std::string& method, std::string& path,
        qore_http_header_pairs_t& out, ExceptionSink* xsink) {
    if (!headers) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 request headers are required");
        return -1;
    }

    out.reserve(headers->size() + 4);
    ConstHashIterator hi(headers);
    while (hi.next()) {
        const char* key = hi.getKey();
        // Pseudo-headers are protocol controls and retain their string-only semantics.
        size_t first = out.size();
        qore_append_http_header(key, hi.get(), out, key[0] == ':');
        if (key[0] == ':') {
            std::string* control = !strcmp(key, ":method") ? &method : (!strcmp(key, ":path") ? &path : nullptr);
            if (control) {
                for (size_t i = first; i < out.size(); ++i) {
                    if (!out[i].second.empty()) {
                        *control = out[i].second;
                    }
                }
            }
        }
    }
    if (method.empty() || path.empty()) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 request '%s' header is missing or empty",
            method.empty() ? ":method" : ":path");
        return -1;
    }
    return 0;
}

static bool qore_http_is_ows(char c) {
    return c == ' ' || c == '\t';
}

bool qore_find_http_media_type_param(const char* content_type, const char* name,
        qore_http_media_type_param& param) {
    if (!content_type) {
        return false;
    }
    assert(name && *name);
    size_t name_len = strlen(name);
    // the type and subtype contain no ';', so the first one begins the first parameter
    const char* p = strchr(content_type, ';');
    while (p) {
        const char* begin = p++;
        while (qore_http_is_ows(*p)) {
            ++p;
        }
        const char* pname = p;
        while (*p && *p != '=' && *p != ';' && !qore_http_is_ows(*p)) {
            ++p;
        }
        size_t pname_len = p - pname;
        while (qore_http_is_ows(*p)) {
            ++p;
        }
        std::string value;
        if (*p == '=') {
            ++p;
            while (qore_http_is_ows(*p)) {
                ++p;
            }
            if (*p == '"') {
                // quoted-string: a ';' inside it is part of the value
                ++p;
                while (*p && *p != '"') {
                    if (*p == '\\' && p[1]) {
                        ++p;
                    }
                    value += *p++;
                }
                if (*p == '"') {
                    ++p;
                }
            } else {
                const char* v = p;
                while (*p && *p != ';' && !qore_http_is_ows(*p)) {
                    ++p;
                }
                value.assign(v, p - v);
                if (value.size() >= 2 && value.front() == '\'' && value.back() == '\'') {
                    value = value.substr(1, value.size() - 2);
                }
            }
        }
        // anything else before the next ';' is not part of the value
        while (*p && *p != ';') {
            ++p;
        }
        if (pname_len == name_len && !strncasecmp(pname, name, name_len)) {
            param.value = std::move(value);
            param.begin = begin - content_type;
            param.end = p - content_type;
            return true;
        }
        if (!*p) {
            break;
        }
    }
    return false;
}

extern qore_classid_t CID_ASYNCIOCONTROLLER;
extern QoreClass* QC_EVENTNOTIFIER;

static const QoreTypeInfo* qore_socket_get_poll_result_queue_type_info() {
    type_vec_t args;
    args.push_back(hashdeclSocketPollResultInfo->getTypeInfo(false));
    return QC_QUEUE->getTypeInfo(args, false);
}

static QoreObject* qore_socket_new_poll_result_queue_object(Queue* queue) {
    QoreObject* obj = new QoreObject(QC_QUEUE, getProgram(), queue);
    obj->setInstantiatedTypeInfo(qore_socket_get_poll_result_queue_type_info());
    return obj;
}

static int qore_socket_close_private_from_controller(qore_socket_private* priv);

#ifdef DEBUG
QoreSandboxDbgDropPolicyHelper::QoreSandboxDbgDropPolicyHelper() : old(qore_sandbox_dbg_set_drop_policy(true)) {
}

QoreSandboxDbgDropPolicyHelper::~QoreSandboxDbgDropPolicyHelper() {
    qore_sandbox_dbg_set_drop_policy(old);
}
#endif

//! Returns a reference to the sandbox manager whose network policy applies to the calling thread, if any
/** Socket operations run on the async I/O controller's threads, which have no Program and therefore no sandbox, so
    every operation resolves the manager when it is created, on the thread that requests it, and keeps it for the
    checks it makes later.  A policy check honors an active policy barrier, so trusted infrastructure called with
    SandboxManager::callWithSystemPolicy() does not inherit a sandboxed caller's network policy.  The policy lookup
    fails closed: a sandboxed Program whose policy cannot be resolved gets a manager that denies every access
    (issues #6913, #6942)
*/
QoreSandboxManager* qore_socket_ref_policy_sandbox_manager() {
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (!smh) {
        return nullptr;
    }
    QoreSandboxManager* sm = smh.get();
    sm->ref();
    return sm;
}

static QoreSandboxManager* qore_socket_ref_sandbox_manager(QoreSandboxManager* sm) {
    if (!sm) {
        return qore_socket_ref_policy_sandbox_manager();
    }

    sm->ref();
    return sm;
}

#ifdef _Q_WINDOWS
static int qore_windows_set_errno(int rc);
#endif

static int qore_input_stream_pollable_descriptor(InputStream* is, const char* err, ExceptionSink* xsink) {
    if (!is->supportsNonBlockingIo()) {
        return -1;
    }

    int fd = is->getPollableDescriptor();
    if (fd < 0) {
        xsink->raiseException(err, "InputStream reports non-blocking I/O support but returned no pollable descriptor");
    }
    return fd;
}

static int qore_output_stream_pollable_descriptor(OutputStream* os, const char* err, ExceptionSink* xsink) {
    if (!os->supportsNonBlockingIo()) {
        return -1;
    }

    int fd = os->getPollableDescriptor();
    if (fd < 0) {
        xsink->raiseException(err, "OutputStream reports non-blocking I/O support but returned no pollable descriptor");
    }
    return fd;
}

void se_in_op(const char* cname, const char* meth, ExceptionSink* xsink) {
    assert(xsink);
    xsink->raiseException("SOCKET-IN-CALLBACK", "calls to %s::%s() cannot be made from a callback on an operation on "
        "the same socket", cname, meth);
}

void se_in_op_thread(const char* cname, const char* meth, ExceptionSink* xsink) {
    assert(xsink);
    xsink->raiseException("SOCKET-IN-CALLBACK", "calls to %s::%s() cannot be made from another thread while a "
        "callback operation is in progress on the same socket", cname, meth);
}

void se_not_open(const char* cname, const char* meth, ExceptionSink* xsink, const char* extra) {
    assert(xsink);
    QoreStringNode* desc = new QoreStringNodeMaker("socket must be opened before %s::%s() call", cname, meth);
    if (extra) {
        desc->sprintf(" (%s)", extra);
    }
    xsink->raiseException("SOCKET-NOT-OPEN", desc);
}

void se_timeout(const char* cname, const char* meth, int timeout_ms, ExceptionSink* xsink, const char* extra) {
    assert(xsink);
    QoreStringNodeHolder desc(new QoreStringNodeMaker("timed out after %d millisecond%s in %s::%s() call", timeout_ms,
        timeout_ms == 1 ? "" : "s", cname, meth));
    if (extra) {
        desc->sprintf(" (%s)", extra);
    }
    xsink->raiseException("SOCKET-TIMEOUT", desc.release());
}

void se_closed(const char* cname, const char* mname, ExceptionSink* xsink) {
    assert(xsink);
    xsink->raiseException("SOCKET-CLOSED", "error in %s::%s(): remote end closed the connection", cname, mname);
}

static int qore_socket_plain_data_available(qore_socket_private* priv, const char* mname, ExceptionSink* xsink) {
    qore_socket_private::IoUseHelper io_use(*priv);
    unsigned loop = 0;
    while (true) {
        char c;
        ssize_t rc = ::recv(io_use.getDescriptor(), &c, 1, MSG_PEEK | MSG_DONTWAIT);
        if (rc > 0) {
            return 1;
        }
        if (rc == 0) {
            qore_socket_close_private_from_controller(priv);
            se_closed("Socket", mname, xsink);
            return -1;
        }

        int e = sock_get_error();
        if (e == EINTR) {
            if (++loop >= max_nonblock_ops) {
                return 0;
            }
            continue;
        }
        if (e == EAGAIN
#ifdef EWOULDBLOCK
                || e == EWOULDBLOCK
#endif
                ) {
            return 0;
        }

        xsink->raiseErrnoException("SOCKET-RECV-ERROR", e, "error while executing Socket::%s()", mname);
        return -1;
    }
}

static bool qore_socket_is_accepting(qore_socket_private* priv) {
#ifdef SO_ACCEPTCONN
    int val = 0;
    socklen_t len = sizeof(val);
    if (!getsockopt(priv->sock, SOL_SOCKET, SO_ACCEPTCONN, (GETSOCKOPT_ARG_4)&val, &len)) {
        return val || priv->listening;
    }
#endif
    return priv->listening;
}

static int qore_socket_poll_fd_revents_now(int fd, short events, short& revents, const char* err, const char* desc,
        ExceptionSink* xsink) {
    unsigned loop = 0;
    while (true) {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = events;
        pfd.revents = 0;

        // the descriptor can be a stream's named pipe, whose end only select(2) reports on Darwin (see
        // QorePollCompat.h)
        int rc = qore_poll_compat(&pfd, 1, 0);
        if (rc >= 0) {
            revents = rc > 0 ? pfd.revents : 0;
            return rc > 0 ? 1 : 0;
        }
        int e = errno;
        if (e == EINTR && ++loop < max_nonblock_ops) {
            continue;
        }
        revents = 0;
        xsink->raiseException(err, "poll() on %s fd failed: %s", desc, strerror(e));
        return -1;
    }
}

static int qore_socket_poll_fd_now(int fd, short events, const char* err, const char* desc, ExceptionSink* xsink) {
    short revents;
    return qore_socket_poll_fd_revents_now(fd, events, revents, err, desc, xsink);
}

static int qore_socket_set_raw_error(int rc) {
#ifdef _Q_WINDOWS
    WSASetLastError(rc);
    return qore_windows_set_errno(rc);
#else
    errno = rc;
    return errno;
#endif
}

#if defined(DEBUG) && !defined(_Q_WINDOWS)
std::atomic<int> qore_dbg_connect_error_after_so_error_read{0};
std::atomic<int> qore_dbg_connect_first_error_after_so_error_read{0};
std::atomic<int> qore_dbg_errno_after_connect_close{0};

void qore_socket_dbg_errno_after_connect_close() {
    int e = qore_dbg_errno_after_connect_close.load(std::memory_order_relaxed);
    if (e) {
        errno = e;
    }
}

namespace {
//! The socket state that qore_dbg_connect_error_after_so_error_read models during one check of a connect
struct QoreSocketDbgConnectFailure {
    //! the descriptor whose connect fails after its pending error was read as 0
    int fd;
    //! the connect's error, pending in SO_ERROR until it is read
    int err;
};

//! The connect that fails during the calling thread's check of a connect; fd < 0 if none
/** Set and cleared within one call of qore_socket_check_connect_ready(), which reads it only in its own thread
*/
thread_local QoreSocketDbgConnectFailure qore_socket_dbg_connect_failure = {-1, 0};

//! Ends the connect failure that the hook models when the check of the connect returns
struct QoreSocketDbgConnectFailureScope {
    ~QoreSocketDbgConnectFailureScope() {
        qore_socket_dbg_connect_failure = {-1, 0};
    }
};
}
#endif

//! Reads the pending error of a socket (SO_ERROR), which the read clears
/** @return 0 if read (in @p val), QORE_SOCKET_ERROR with the error in errno (WSAGetLastError() on Windows) if not
*/
static int qore_socket_read_pending_error(int fd, int& val) {
#if defined(DEBUG) && !defined(_Q_WINDOWS)
    if (qore_socket_dbg_connect_failure.fd >= 0 && qore_socket_dbg_connect_failure.fd == fd) {
        // the connect's error is pending, as the kernel keeps it, until it is read
        val = qore_socket_dbg_connect_failure.err;
        qore_socket_dbg_connect_failure.err = 0;
        return 0;
    }
#endif
    val = 0;
    socklen_t lon = sizeof(val);
    return getsockopt(fd, SOL_SOCKET, SO_ERROR, (GETSOCKOPT_ARG_4)&val, &lon);
}

//! Makes the zero-byte send that confirms the connection of a nonblocking connect
/** @return 0 if sent, -1 with the error in errno (WSAGetLastError() on Windows) if not
*/
static int qore_socket_send_connect_probe(int fd) {
#if defined(DEBUG) && !defined(_Q_WINDOWS)
    if (qore_socket_dbg_connect_failure.fd >= 0 && qore_socket_dbg_connect_failure.fd == fd) {
        // as on Darwin: the connect's failure has marked the socket unable to send, which the send reports before it
        // checks the pending error
        errno = EPIPE;
        return -1;
    }
#endif
    return ::send(fd, nullptr, 0, 0);
}

//! Confirms the connection of a nonblocking connect whose pending error (SO_ERROR) was read as 0
/** Makes a zero-byte send; when the connect failed after its pending error was read, the error the send fails with
    describes the state of the socket (EPIPE on Darwin), so the connect's own error, which is still pending, is taken
    from SO_ERROR instead

    @return 0 = connected, 1 = still in progress, -1 = the connect failed: errno (WSAGetLastError() on Windows) is the
    connect's error
*/
static int qore_socket_confirm_connect(int fd) {
    // Try a zero-byte send to confirm connection.  This is needed on macOS,
    // where poll() may report writable readiness before connect completion.
    unsigned loop = 0;
    while (true) {
        int rc = qore_socket_send_connect_probe(fd);
        if (!rc) {
            return 0;
        }
        int e = sock_get_error();
        if (e == EINPROGRESS || e == EAGAIN || e == ENOTCONN) {
            return 1;
        }
        if (e == EINTR) {
            // Yield after a bounded number of immediate retries so a signal storm cannot monopolize an async I/O
            // worker.  A zero-byte send has no partial-progress state, so retrying it is safe on every supported
            // platform.
            if (++loop >= max_nonblock_ops) {
                return 1;
            }
            continue;
        }
        // The connect can fail after the caller read SO_ERROR as 0 and before this send: the send then reports the
        // state the failure left the socket in, not why the connect failed (Darwin reports EPIPE for a connection
        // that was refused or that timed out, as the failure marks the socket unable to send before the send
        // checks the pending error), while the connect's own error is still pending in SO_ERROR
        int raw = sock_get_raw_error();
        // a read that a signal interrupts is made again, a bounded number of times; if it cannot be made, the
        // send's error is reported
        for (unsigned rloop = 0; rloop < max_nonblock_ops; ++rloop) {
            int val;
            if (qore_socket_read_pending_error(fd, val) != QORE_SOCKET_ERROR) {
                if (val) {
                    raw = val;
                }
                break;
            }
            if (sock_get_error() != EINTR) {
                break;
            }
        }
        qore_socket_set_raw_error(raw);
        return -1;
    }
}

// returns 0 = connected, 1 = still in progress, -1 = error with the connect's error in errno (WSAGetLastError() on
// Windows)
static int qore_socket_check_connect_ready(int fd) {
#if defined(DEBUG) && !defined(_Q_WINDOWS)
    QoreSocketDbgConnectFailureScope dbg_failure_scope;
#endif
    unsigned loop = 0;
    int val;
    while (true) {
        if (qore_socket_read_pending_error(fd, val) != QORE_SOCKET_ERROR) {
            break;
        }
        int e = sock_get_error();
        if (e != EINTR) {
            return -1;
        }
        // Bound immediate retries so a signal storm cannot monopolize an async I/O worker.
        // The connected socket remains writable, so returning "in progress" schedules another
        // readiness pass without turning a transient interruption into a connection failure.
        if (++loop >= max_nonblock_ops) {
            return 1;
        }
    }

    if (val) {
        int e = qore_socket_set_raw_error(val);
        if (e == EINPROGRESS || e == EAGAIN || e == ENOTCONN) {
            return 1;
        }
        return -1;
    }

#if defined(DEBUG) && !defined(_Q_WINDOWS)
    {
        // the first check that reads the pending error as 0 takes the first error, if set, and the others the error
        // of every check
        int err = 0;
        if (qore_dbg_connect_first_error_after_so_error_read.load(std::memory_order_relaxed)) {
            err = qore_dbg_connect_first_error_after_so_error_read.exchange(0, std::memory_order_relaxed);
        }
        if (!err) {
            err = qore_dbg_connect_error_after_so_error_read.load(std::memory_order_relaxed);
        }
        if (err) {
            // the connect fails now, after its pending error was read as 0
            qore_socket_dbg_connect_failure = {fd, err};
        }
    }
#endif

    return qore_socket_confirm_connect(fd);
}

//! returns true if the exception in \a xsink is the error of an access to a deleted object or its private data, which
//! the submission of the operation of a socket that another thread deletes raises (Socket::poll(), qore#7779)
static bool qore_socket_poll_is_deleted_object_error(ExceptionSink& xsink) {
    if (!xsink.isException()) {
        return false;
    }
    // the error can be an inline short string
    QoreStringDataHelper err(xsink.getExceptionErr());
    if (!err) {
        return false;
    }
    return !strcmp(err.c_str(), "OBJECT-ALREADY-DELETED") || !strcmp(err.c_str(), "OBJECT-INCOMPATIBLE");
}

static void qore_socket_raise_poll_result_exception(const QoreHashNode* ex, ExceptionSink* xsink) {
    QoreValue err = ex->getKeyValue("err");
    QoreValue desc = ex->getKeyValue("desc");
    QoreValue arg = ex->getKeyValue("arg");
    QoreStringValueHelper err_str(err);
    // an operation that ended with an error while the thread is cancelled reports the cancellation, whatever ended
    // it: a close of its socket by the code that the cancellation ends, or the peer's reaction to that (issue #5793)
    if (qore_socket_raise_pending_cancel("socket operation", xsink)) {
        return;
    }
    QoreStringValueHelper desc_str(desc);
    xsink->raiseException(
        err.getType() == NT_STRING && err_str
            ? new QoreStringNode(**err_str)
            : new QoreStringNode("ASYNC-IO-ERROR"),
        desc.getType() == NT_STRING && desc_str
            ? new QoreStringNode(**desc_str)
            : new QoreStringNode("async socket operation failed"),
        arg.refSelf());
}

static bool qore_socket_exec_exception_is(const QoreHashNode& ex, const char* err) {
    QoreValue ex_err = ex.getKeyValue("err");
    // note: the data helper reads an inline short string without allocating
    return QoreStringDataHelper(ex_err) == err;
}

static int qore_socket_private_check_async_sequence_allowed_intern(const qore_socket_private& priv,
        ExceptionSink* xsink, unsigned direction, int tid) {
    int index = my_socket_priv::getAsyncSequenceIndex(direction);
    if (priv.async_sequence_count[index] && priv.async_sequence_owner_tid[index] != tid) {
        xsink->raiseException("SOCKET-ASYNC-MODE-ERROR",
            "cannot start a controller-backed %s operation while TID %d owns a controller-backed %s operation "
            "on the socket",
            my_socket_priv::getNonBlockDirectionName(direction), priv.async_sequence_owner_tid[index],
            my_socket_priv::getNonBlockDirectionName(direction));
        return -1;
    }
    return 0;
}

int qore_socket_private::checkAsyncSequenceAllowedForTid(ExceptionSink* xsink, unsigned direction, int tid) const {
    AutoLocker al(async_sequence_m);

    unsigned flags = direction & NB_ALL;
    if ((flags & NB_SEND) && qore_socket_private_check_async_sequence_allowed_intern(*this, xsink, NB_SEND, tid)) {
        return -1;
    }
    if ((flags & NB_RECV) && qore_socket_private_check_async_sequence_allowed_intern(*this, xsink, NB_RECV, tid)) {
        return -1;
    }
    if ((flags & NB_CONNECT)
            && qore_socket_private_check_async_sequence_allowed_intern(*this, xsink, NB_CONNECT, tid)) {
        return -1;
    }
    return 0;
}

static void qore_socket_private_start_async_sequence_io_intern(qore_socket_private& priv, unsigned direction,
        int tid) {
    int index = my_socket_priv::getAsyncSequenceIndex(direction);
    assert(!priv.async_sequence_count[index] || priv.async_sequence_owner_tid[index] == tid);
    if (!priv.async_sequence_count[index]) {
        priv.async_sequence_owner_tid[index] = tid;
    }
    ++priv.async_sequence_count[index];
}

int qore_socket_private::startAsyncSequenceIo(ExceptionSink* xsink, unsigned direction) {
    AutoLocker al(async_sequence_m);

    int tid = q_gettid();
    unsigned flags = direction & NB_ALL;
    if ((flags & NB_SEND) && qore_socket_private_check_async_sequence_allowed_intern(*this, xsink, NB_SEND, tid)) {
        return -1;
    }
    if ((flags & NB_RECV) && qore_socket_private_check_async_sequence_allowed_intern(*this, xsink, NB_RECV, tid)) {
        return -1;
    }
    if ((flags & NB_CONNECT)
            && qore_socket_private_check_async_sequence_allowed_intern(*this, xsink, NB_CONNECT, tid)) {
        return -1;
    }

    if (flags & NB_SEND) {
        qore_socket_private_start_async_sequence_io_intern(*this, NB_SEND, tid);
    }
    if (flags & NB_RECV) {
        qore_socket_private_start_async_sequence_io_intern(*this, NB_RECV, tid);
    }
    if (flags & NB_CONNECT) {
        qore_socket_private_start_async_sequence_io_intern(*this, NB_CONNECT, tid);
    }
    return 0;
}

static void qore_socket_private_clear_async_sequence_io_intern(qore_socket_private& priv, unsigned direction,
        int tid) {
    int index = my_socket_priv::getAsyncSequenceIndex(direction);
    assert(priv.async_sequence_count[index] > 0);
    assert(priv.async_sequence_owner_tid[index] == tid);
    --priv.async_sequence_count[index];
    if (!priv.async_sequence_count[index]) {
        priv.async_sequence_owner_tid[index] = -1;
    }
}

void qore_socket_private::clearAsyncSequenceIo(unsigned direction) {
    AutoLocker al(async_sequence_m);

    int tid = q_gettid();
    unsigned flags = direction & NB_ALL;
    if (flags & NB_SEND) {
        qore_socket_private_clear_async_sequence_io_intern(*this, NB_SEND, tid);
    }
    if (flags & NB_RECV) {
        qore_socket_private_clear_async_sequence_io_intern(*this, NB_RECV, tid);
    }
    if (flags & NB_CONNECT) {
        qore_socket_private_clear_async_sequence_io_intern(*this, NB_CONNECT, tid);
    }
}

class QoreSocketRawAsyncIoGuard {
public:
    DLLLOCAL QoreSocketRawAsyncIoGuard(qore_socket_private& priv, ExceptionSink* xsink, unsigned direction)
            : priv(priv), direction(direction & NB_ALL) {
        SocketSyncPoll::assertNotOnIoThread("Socket", "sync", xsink);
        if (qore_on_async_io_thread() || (xsink && *xsink)) {
            return;
        }
        active = this->direction && !priv.startAsyncSequenceIo(xsink, this->direction);
    }

    DLLLOCAL ~QoreSocketRawAsyncIoGuard() {
        if (active) {
            priv.clearAsyncSequenceIo(direction);
        }
    }

    DLLLOCAL explicit operator bool() const {
        return active;
    }

private:
    qore_socket_private& priv;
    unsigned direction;
    bool active = false;
};

static bool qore_socket_parse_bind_name(const char* bind_name, std::string& host, std::string& service, int& family);
static int qore_socket_sandbox_proto(int family, int socktype);
static int qore_socket_check_unix_sandbox(QoreSandboxManager* sm, const char* path, bool bind,
        ExceptionSink* xsink);
static int qore_socket_bind_unix_direct(QoreSocket* s, const char* name, int socktype, int protocol,
        QoreSandboxManager* sandbox_manager, ExceptionSink* xsink);
static int qore_socket_bind_sockaddr_direct(QoreSocket* s, const struct sockaddr* addr, int size,
        QoreSandboxManager* sandbox_manager, ExceptionSink* xsink);
static int qore_socket_listen_direct(QoreSocket* s, int backlog, ExceptionSink* xsink);
static int qore_socket_shutdown_direct(QoreSocket* s);
static int qore_socket_set_no_delay_direct(QoreSocket* s, int nodelay);
static int qore_socket_get_no_delay_direct(QoreSocket* s);
static int qore_socket_set_user_timeout_direct(QoreSocket* s, int ms);
static int qore_socket_get_user_timeout_direct(QoreSocket* s);
static int qore_socket_set_socket_timeout_direct(QoreSocket* s, int optname, int ms);
static int qore_socket_get_socket_timeout_direct(QoreSocket* s, int optname);
static int qore_socket_get_port_direct(QoreSocket* s);
static bool qore_socket_exec_process_sse_char(qore_socket_private* priv, QoreString& str, int& eol_count, char c);

//! Raises SSE-EVENT-TOO-LARGE if a server-sent event being read exceeds the maximum event size
/** @param event_data the event read so far
    @param max_event_size the maximum size of an event in bytes; <= 0 means no limit
    @param xsink exception sink

    @return 0 for OK, -1 if an exception was raised
*/
static int qore_socket_check_sse_event_size(const QoreString& event_data, int64 max_event_size,
        ExceptionSink* xsink) {
    if (max_event_size > 0 && static_cast<int64>(event_data.size()) > max_event_size) {
        xsink->raiseException("SSE-EVENT-TOO-LARGE", "the server-sent event exceeds the maximum event size of %lld "
            "bytes", static_cast<long long>(max_event_size));
        return -1;
    }
    return 0;
}

//! Raises the exception of a read whose data could not be made a string, as the memory could not be allocated
/** The size of the data read can come from the peer, so the read fails without ending the process (issue 7417)
*/
static void qore_socket_raise_recv_string_memory_error(ExceptionSink* xsink, size_t len) {
    xsink->raiseException("SOCKET-RECV-ERROR", "the memory for a string of the " QLLD " bytes received could not "
        "be allocated", (int64)len);
}

//! reallocates the buffer of the text of a header received for its NUL terminator, as q_realloc() does: the buffer
//! is freed if the memory cannot be allocated
/** @param site where the header is read, for the dbg_fail_http_header_text_alloc() test hook
*/
static void* qore_socket_header_text_realloc(void* buf, size_t size, const char* site) {
#ifdef DEBUG
    // test hook: the allocation fails
    if (qore_dbg_http_header_text_alloc_must_fail(site)) {
        free(buf);
        return nullptr;
    }
#endif
    return q_realloc(buf, size);
}

int qore_socket_append_http_body(ExceptionSink* xsink, BinaryNode* body_bin, QoreString* body_str,
        const void* data, size_t size) {
    if (!size) {
        return 0;
    }
    if (body_bin) {
        size_t old_size = body_bin->size();
        // the body is unchanged if the memory cannot be allocated
        body_bin->append(data, size);
        if (body_bin->size() == old_size + size) {
            return 0;
        }
    } else {
        // the memory for the data and the terminator is allocated first, so that the concatenation does not grow the
        // string
        if (size <= SIZE_MAX - body_str->size() - 1
            && !qore_string_private::get(*body_str)->tryGrow(body_str->size() + size + 1)) {
            body_str->concat(static_cast<const char*>(data), size);
            return 0;
        }
    }
    xsink->raiseException("SOCKET-RECV-ERROR", "the memory for an HTTP message body of " QLLD " bytes could not be "
        "allocated", (int64)((body_bin ? body_bin->size() : body_str->size()) + size));
    return -1;
}

static int qore_socket_close_private_from_controller(qore_socket_private* priv) {
    priv->prepareForClose();
    return priv->close();
}

static int qore_socket_close_from_controller(QoreSocket* s) {
    return qore_socket_close_private_from_controller(qore_socket_private::get(*s));
}

//! Returns the key that the operations of the socket are registered under with the async I/O controller
/** The operations of a socket wrapped by a Socket object are registered under the Socket object's identity (which is
    its route key; see qore_socket_private::async_io_route_key), those of any other socket under its pointer hash.
*/
std::string qore_socket_async_io_route_key(const qore_socket_private* priv) {
    if (!priv->async_io_route_key.empty()) {
        return priv->async_io_route_key;
    }
    QoreString tmp;
    qore_get_ptr_hash(tmp, priv);
    return tmp.c_str();
}

static void qore_socket_wake_async_controller(qore_socket_private* priv) {
    if (qore_on_async_io_thread()) {
        return;
    }

    ExceptionSink xsink;
    ReferenceHolder<QoreObject> ctl_obj(qore_get_async_io_controller_obj(&xsink), &xsink);
    ReferenceHolder<AsyncIoControllerPriv> ctrl(
        !xsink && ctl_obj
            ? static_cast<AsyncIoControllerPriv*>(
                (*ctl_obj)->getReferencedPrivateData(CID_ASYNCIOCONTROLLER, &xsink))
            : nullptr,
        &xsink);
    if (!xsink && ctrl) {
        ctrl->wakeSocket(qore_socket_async_io_route_key(priv));
    }
    xsink.clear();
}

class QoreSocketControllerPollable : public AsyncIoRoutedPollable {
public:
    DLLLOCAL QoreSocketControllerPollable(QoreSocket* sock, bool use_outer_lock = true)
            : QoreSocketControllerPollable(qore_socket_private::get(*sock), use_outer_lock) {
    }

    DLLLOCAL QoreSocketControllerPollable(qore_socket_private* priv, bool use_outer_lock = true)
            : priv(priv), close_lock(use_outer_lock ? priv->outer_lock : nullptr) {
        priv->ref();
        QoreString tmp;
        qore_get_ptr_hash(tmp, priv);
        identity_hash = tmp.c_str();
    }

    DLLLOCAL ~QoreSocketControllerPollable() {
        priv->deref();
    }

    DLLLOCAL qore_socket_private* getPollSocket() const override {
        return priv;
    }

    DLLLOCAL virtual int getPollableDescriptor() const override {
        return priv->sock;
    }

    DLLLOCAL virtual int holdPollableDescriptor(int fd, std::shared_ptr<void>& hold) const override {
        std::shared_ptr<qore_socket_private::DescriptorHold> h = qore_socket_private::DescriptorHold::take(*priv, fd);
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
        return priv->async_io_route_key.empty() ? identity_hash : priv->async_io_route_key;
    }

    DLLLOCAL virtual void closeIo(ExceptionSink*) override {
        priv->prepareForClose();
        if (close_lock) {
            AutoLocker al(*close_lock);
            closeIoLocked();
        } else {
            closeIoLocked();
        }
    }

    DLLLOCAL virtual bool hasPendingData() const override {
        if (priv->buflen) {
            return true;
        }
        if (qore_socket_private::SslRef ssl = priv->getSsl()) {
            if (ssl->pending() > 0) {
                return true;
            }
        }
        Http2SessionPtr session = priv->h2_session.get();
        // not output that the socket refused: the operation waits for the socket to become writable, and running it
        // at once again and again would only repeat the refused write while the peer does not read
        // (qoretechnologies/qore#7641)
        return session && (session->hasStreamData() || session->wantWriteNow());
    }

private:
    //! Closes the socket; a socket with no descriptor gets none from a connection being made (qore#7003)
    DLLLOCAL void closeIoLocked() {
        if (!priv->endConnectIfNoDescriptor()) {
            priv->shutdown_direct();
            priv->close();
        }
    }

    qore_socket_private* priv;
    QoreThreadLock* close_lock;
    std::string identity_hash;
};

class QoreSocketControllerDataAvailablePollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerDataAvailablePollOperation(QoreSocket* sock) : sock(sock) {
    }

    DLLLOCAL virtual bool goalReached() const override {
        return ready;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        waiting = false;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        qore_socket_private* priv = qore_socket_private::get(*sock);

        if (ready) {
            return nullptr;
        }
        if (priv->sock == QORE_INVALID_SOCKET) {
            se_not_open("Socket", "isDataAvailable", xsink);
            return nullptr;
        }
        if (priv->buflen) {
            ready = true;
            return nullptr;
        }

        qore_socket_private::IoUseHelper io_use(*priv);
        if (SSLSocketHelper* ssl = io_use.getSsl()) {
            size_t real_io = 0;
            OptionalNonBlockingHelper nbh(*priv, true, xsink);
            if (*xsink) {
                return nullptr;
            }
            int rc = ssl->doNonBlockingIo(xsink, "isDataAvailable", priv->rbuf, 1, PEEK, real_io);
            if (*xsink) {
                return nullptr;
            }
            if (!rc) {
                ready = real_io > 0;
                return nullptr;
            }
            return getSocketPollInfoHash(xsink, rc);
        }

        if (qore_socket_is_accepting(priv)) {
            if (!waiting) {
                waiting = true;
                return getSocketPollInfoHash(xsink, SOCK_POLLIN);
            }

            ready = true;
            return nullptr;
        }

        int data_available = qore_socket_plain_data_available(priv, "isDataAvailable", xsink);
        if (*xsink) {
            return nullptr;
        }
        if (data_available > 0) {
            ready = true;
            return nullptr;
        }

        waiting = true;
        return getSocketPollInfoHash(xsink, SOCK_POLLIN);
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return ready;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return ready ? "data-available" : "waiting-read";
    }

private:
    QoreSocket* sock;
    bool waiting = false;
    bool ready = false;
};

class QoreSocketControllerReadinessPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerReadinessPollOperation(QoreSocket* sock, int events, const char* method_name,
            const char* waiting_state, const char* ready_state) : sock(sock), events(events),
            method_name(method_name), waiting_state(waiting_state), ready_state(ready_state) {
    }

    DLLLOCAL virtual bool goalReached() const override {
        return ready;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        waiting = false;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (ready) {
            return nullptr;
        }

        qore_socket_private* priv = qore_socket_private::get(*sock);
        if (priv->sock == QORE_INVALID_SOCKET) {
            se_not_open("Socket", method_name, xsink);
            return nullptr;
        }
        if (!waiting) {
            waiting = true;
            return getSocketPollInfoHash(xsink, events);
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

private:
    QoreSocket* sock;
    int events;
    const char* method_name;
    const char* waiting_state;
    const char* ready_state;
    bool waiting = false;
    bool ready = false;
};

class QoreSocketHttp2StreamDrainPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketHttp2StreamDrainPollOperation(Http2SessionPtr h2, int32_t stream_id)
            : h2(std::move(h2)), stream_id(stream_id) {
    }

    DLLLOCAL QoreSocketHttp2StreamDrainPollOperation(QoreSocket* sock, int32_t stream_id)
            : sock(sock), stream_id(stream_id) {
    }

    DLLLOCAL ~QoreSocketHttp2StreamDrainPollOperation() override {
        ExceptionSink xsink;
        cleanup(&xsink);
        if (xsink) {
            xsink.clear();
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
        if (h2) {
            return true;
        }
        assert(sock);
        qore_socket_private* priv = qore_socket_private::get(*sock);
        h2 = priv->h2_session;
        if (!h2) {
            xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
            return false;
        }
        return true;
    }

    DLLLOCAL int checkDrain(ExceptionSink* xsink) {
        if (!ensureSession(xsink)) {
            return -1;
        }
        return h2->waitForStreamDrain(stream_id, 0);
    }

    DLLLOCAL int registerWaiter(ExceptionSink* xsink) {
        if (!ensureSession(xsink)) {
            return -1;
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
        if (registered && waiter_sock_obj) {
            h2->unregisterStreamDrainWaiter(waiter_sock_obj, xsink);
            registered = false;
        }
        if (waiter_sock_obj) {
            waiter_sock_obj->deref(xsink);
            waiter_sock_obj = nullptr;
        }
    }

    QoreSocket* sock = nullptr;
    Http2SessionPtr h2;
    QoreObject* waiter_sock_obj = nullptr;
    int32_t stream_id;
    int output = -1;
    bool done = false;
    bool registered = false;
    bool wake_requested = false;
};

static QoreHashNode* qore_socket_make_sockaddr_output(const struct sockaddr_storage& addr, socklen_t len,
        const std::string& socketname, const std::string& hostname = std::string(), int v6only = -1) {
    QoreHashNode* h = new QoreHashNode(autoTypeInfo);
    BinaryNode* b = new BinaryNode();
    b->append(&addr, sizeof(addr));
    h->setKeyValue("addr", b, nullptr);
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
    return h;
}

class QoreSocketControllerAddressInfoPollOperation : public SocketPollOperationBase {
public:
    enum class Action {
        Peer,
        Socket,
    };

    DLLLOCAL QoreSocketControllerAddressInfoPollOperation(QoreSocket* sock, Action action, bool host_lookup)
            : sock(sock), action(action), host_lookup(host_lookup) {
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
            qore_socket_private* priv = qore_socket_private::get(*sock);
            int rc = action == Action::Peer
                ? priv->getPeerSockAddr(xsink, addr, len)
                : priv->getSocketSockAddr(xsink, addr, len, &v6only);
            if (rc) {
                done = true;
                return nullptr;
            }
            socketname = priv->socketname;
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
        return success ? qore_socket_make_sockaddr_output(addr, len, socketname, hostname, v6only) : QoreValue();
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
        QoreHashNode* rv = getSocketPollInfoHash(xsink, 0, extra_fds);
        if (*xsink) {
            return nullptr;
        }
        int poll_timeout_ms = resolver->getPollTimeoutMs();
        rv->setKeyValue("poll_timeout_ms", poll_timeout_ms >= 0 ? poll_timeout_ms : 1, xsink);
        return rv;
    }

    QoreSocket* sock;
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

class QoreSocketControllerSetupPollOperation : public SocketPollOperationBase {
private:
    enum class Action {
        BindPort,
        BindInterfacePort,
        BindUnix,
        BindInet,
        BindSockaddr,
        BindFamilySockaddr,
        Listen,
        Shutdown,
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
        SetAcceptAllCertificates,
        GetAcceptAllCertificates,
        CaptureRemoteCertificates,
        SetHttp2MaxRequestBodySize,
    };

    DLLLOCAL QoreSocketControllerSetupPollOperation(QoreSocket* sock, const char* name, bool reuseaddr)
            : sock(sock), action(Action::BindUnix), name(name), has_name(true), reuseaddr(reuseaddr),
            socktype(SOCK_STREAM), sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
        if (qore_socket_parse_bind_name(name, this->name, service, family)) {
            action = Action::BindInet;
            has_service = true;
        }
    }

    DLLLOCAL QoreSocketControllerSetupPollOperation(QoreSocket* sock, int port, bool reuseaddr)
            : sock(sock), action(Action::BindPort), reuseaddr(reuseaddr), port(port),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
        service = std::to_string(port);
        has_service = true;
        socktype = SOCK_STREAM;
    }

    DLLLOCAL QoreSocketControllerSetupPollOperation(QoreSocket* sock, const char* iface, int port, bool reuseaddr)
            : sock(sock), action(Action::BindInterfacePort), name(iface), reuseaddr(reuseaddr), port(port),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
        has_name = true;
        service = std::to_string(port);
        has_service = true;
        socktype = SOCK_STREAM;
    }

    DLLLOCAL QoreSocketControllerSetupPollOperation(QoreSocket* sock, const char* name, int socktype, int protocol)
            : sock(sock), action(Action::BindUnix), name(name), socktype(socktype), protocol(protocol),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    }

    DLLLOCAL QoreSocketControllerSetupPollOperation(QoreSocket* sock, const char* name, const char* service,
            bool reuseaddr, int family, int socktype, int protocol)
            : sock(sock), action(Action::BindInet), name(name ? name : ""), service(service ? service : ""),
            reuseaddr(reuseaddr), family(family), socktype(socktype), protocol(protocol),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
        has_name = name;
        has_service = service;
    }

    DLLLOCAL QoreSocketControllerSetupPollOperation(QoreSocket* sock, const struct sockaddr* addr, int size,
            ExceptionSink* xsink)
            : sock(sock), action(Action::BindSockaddr), addr_size(size),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
        copyAddress(addr, size, xsink);
    }

    DLLLOCAL QoreSocketControllerSetupPollOperation(QoreSocket* sock, int family, const struct sockaddr* addr,
            int size, int socktype, int protocol, ExceptionSink* xsink)
            : sock(sock), action(Action::BindFamilySockaddr), family(family), socktype(socktype), protocol(protocol),
            addr_size(size), sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
        copyAddress(addr, size, xsink);
    }

    DLLLOCAL QoreSocketControllerSetupPollOperation(QoreSocket* sock, int backlog)
            : sock(sock), action(Action::Listen), backlog(backlog) {
    }

    DLLLOCAL QoreSocketControllerSetupPollOperation(QoreSocket* sock)
            : sock(sock), action(Action::Shutdown) {
    }

    DLLLOCAL QoreSocketControllerSetupPollOperation(QoreSocket* sock, ConfigAction config_action, int64 value = 0)
            : sock(sock), action(getAction(config_action)), value(value) {
    }

    DLLLOCAL ~QoreSocketControllerSetupPollOperation() override;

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

        // the operation runs on an I/O thread, so its error number is recorded for the requesting thread; it is
        // cleared first so that an error number left by an earlier operation on the I/O thread is never reported
        sock_set_raw_error(0);
        QoreHashNode* rv = continuePollIntern(xsink);
        if (*xsink || (done && rc < 0)) {
            error_code = sock_get_raw_error();
        }
        return rv;
    }

    //! Returns the system error number of a failed operation, 0 if the operation did not fail with one
    DLLLOCAL int getErrorCode() const {
        return error_code;
    }

private:
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink) {
        switch (action) {
            case Action::BindPort:
                return continueBindInet(xsink);
            case Action::BindInterfacePort:
                return continueBindInet(xsink);
            case Action::BindUnix:
                rc = qore_socket_bind_unix_direct(sock, name.c_str(), socktype, protocol, *sandbox_manager,
                    xsink);
                break;
            case Action::BindInet:
                return continueBindInet(xsink);
            case Action::BindSockaddr:
                rc = qore_socket_bind_sockaddr_direct(sock, reinterpret_cast<const struct sockaddr*>(&addr),
                    addr_size, *sandbox_manager, xsink);
                break;
            case Action::BindFamilySockaddr:
                rc = qore_socket_bind_family_sockaddr_direct(sock, family,
                    reinterpret_cast<const struct sockaddr*>(&addr), addr_size, socktype, protocol,
                    *sandbox_manager, xsink);
                break;
            case Action::Listen:
                rc = qore_socket_listen_direct(sock, backlog, xsink);
                break;
            case Action::Shutdown:
                rc = qore_socket_shutdown_direct(sock);
                break;
            case Action::SetNoDelay:
                rc = qore_socket_set_no_delay_direct(sock, static_cast<int>(value));
                break;
            case Action::GetNoDelay:
                rc = qore_socket_get_no_delay_direct(sock);
                break;
            case Action::SetUserTimeout:
                rc = qore_socket_set_user_timeout_direct(sock, static_cast<int>(value));
                break;
            case Action::GetUserTimeout:
                rc = qore_socket_get_user_timeout_direct(sock);
                break;
            case Action::SetSendTimeout:
                rc = qore_socket_set_socket_timeout_direct(sock, SO_SNDTIMEO, static_cast<int>(value));
                break;
            case Action::SetRecvTimeout:
                rc = qore_socket_set_socket_timeout_direct(sock, SO_RCVTIMEO, static_cast<int>(value));
                break;
            case Action::GetSendTimeout:
                rc = qore_socket_get_socket_timeout_direct(sock, SO_SNDTIMEO);
                break;
            case Action::GetRecvTimeout:
                rc = qore_socket_get_socket_timeout_direct(sock, SO_RCVTIMEO);
                break;
            case Action::GetPort:
                rc = qore_socket_get_port_direct(sock);
                break;
            case Action::SetMaxChunkedBodySize: {
                qore_socket_private* priv = qore_socket_private::get(*sock);
                priv->max_chunked_body_size.store(value, std::memory_order_relaxed);
                rc = 0;
                break;
            }
            case Action::SetSslVerifyMode: {
                qore_socket_private* priv = qore_socket_private::get(*sock);
                rc = priv->setSslVerifyMode(static_cast<int>(value), xsink);
                break;
            }
            case Action::GetSslVerifyMode: {
                qore_socket_private* priv = qore_socket_private::get(*sock);
                rc = priv->ssl_verify_mode;
                break;
            }
            case Action::SetAcceptAllCertificates: {
                qore_socket_private* priv = qore_socket_private::get(*sock);
                rc = priv->acceptAllCertificates(value != 0, xsink);
                break;
            }
            case Action::GetAcceptAllCertificates: {
                qore_socket_private* priv = qore_socket_private::get(*sock);
                rc = priv->ssl_accept_all_certs ? 1 : 0;
                break;
            }
            case Action::CaptureRemoteCertificates: {
                qore_socket_private* priv = qore_socket_private::get(*sock);
                rc = priv->ssl_capture_remote_cert ? 1 : 0;
                priv->ssl_capture_remote_cert = value != 0;
                break;
            }
            case Action::SetHttp2MaxRequestBodySize: {
                qore_socket_private* priv = qore_socket_private::get(*sock);
                priv->max_http2_body_size.store(value, std::memory_order_relaxed);
                AutoLocker al(priv->h2_session_lock);
                if (Http2SessionPtr session = priv->h2_session.get()) {
                    session->setMaxRequestBodySize(value);
                }
                rc = 0;
                break;
            }
        }

        done = true;
        return nullptr;
    }

public:
    DLLLOCAL virtual QoreValue getOutput() const override {
        return rc;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        if (done) {
            return "done";
        }
        if (action == Action::Listen) {
            return "listening";
        }
        if (action == Action::Shutdown) {
            return "shutting-down";
        }
        if (isConfigAction()) {
            return "configuring";
        }
        if (resolver) {
            return "resolving";
        }
        return "binding";
    }

    DLLLOCAL bool isConfigAction() const {
        return action == Action::SetNoDelay
            || action == Action::GetNoDelay
            || action == Action::SetUserTimeout
            || action == Action::GetUserTimeout
            || action == Action::SetSendTimeout
            || action == Action::SetRecvTimeout
            || action == Action::GetSendTimeout
            || action == Action::GetRecvTimeout
            || action == Action::GetPort
            || action == Action::SetMaxChunkedBodySize
            || action == Action::SetSslVerifyMode
            || action == Action::GetSslVerifyMode
            || action == Action::SetAcceptAllCertificates
            || action == Action::GetAcceptAllCertificates
            || action == Action::CaptureRemoteCertificates
            || action == Action::SetHttp2MaxRequestBodySize;
    }


    //! Returns true if the action can run on any thread while the controller works on the socket
    /** These actions are one system call (setsockopt()/getsockopt()/getsockname()) or a store to an atomic, so they
        need no serialization with the operations of the controller; the SSL actions reconfigure the live SSL object
        and must be serialized with them.
    */
    DLLLOCAL bool isThreadSafeConfigAction() const {
        return isConfigAction()
            && action != Action::SetSslVerifyMode
            && action != Action::GetSslVerifyMode
            && action != Action::SetAcceptAllCertificates
            && action != Action::GetAcceptAllCertificates
            && action != Action::CaptureRemoteCertificates;
    }

private:
    DLLLOCAL QoreHashNode* continueBindInet(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getResolverPollInfo(ExceptionSink* xsink) const;

    DLLLOCAL static Action getAction(ConfigAction config_action) {
        switch (config_action) {
            case ConfigAction::SetNoDelay:
                return Action::SetNoDelay;
            case ConfigAction::GetNoDelay:
                return Action::GetNoDelay;
            case ConfigAction::SetUserTimeout:
                return Action::SetUserTimeout;
            case ConfigAction::GetUserTimeout:
                return Action::GetUserTimeout;
            case ConfigAction::SetSendTimeout:
                return Action::SetSendTimeout;
            case ConfigAction::SetRecvTimeout:
                return Action::SetRecvTimeout;
            case ConfigAction::GetSendTimeout:
                return Action::GetSendTimeout;
            case ConfigAction::GetRecvTimeout:
                return Action::GetRecvTimeout;
            case ConfigAction::GetPort:
                return Action::GetPort;
            case ConfigAction::SetMaxChunkedBodySize:
                return Action::SetMaxChunkedBodySize;
            case ConfigAction::SetSslVerifyMode:
                return Action::SetSslVerifyMode;
            case ConfigAction::GetSslVerifyMode:
                return Action::GetSslVerifyMode;
            case ConfigAction::SetAcceptAllCertificates:
                return Action::SetAcceptAllCertificates;
            case ConfigAction::GetAcceptAllCertificates:
                return Action::GetAcceptAllCertificates;
            case ConfigAction::CaptureRemoteCertificates:
                return Action::CaptureRemoteCertificates;
            case ConfigAction::SetHttp2MaxRequestBodySize:
                return Action::SetHttp2MaxRequestBodySize;
        }
        assert(false);
        return Action::GetNoDelay;
    }

    DLLLOCAL void copyAddress(const struct sockaddr* source, int size, ExceptionSink* xsink) {
        if (!source || size <= 0) {
            xsink->raiseException("SOCKET-BIND-ERROR", "invalid socket address for Socket::bind()");
            return;
        }
        if (static_cast<size_t>(size) > sizeof(addr)) {
            xsink->raiseException("SOCKET-BIND-ERROR",
                "socket address size %d exceeds maximum supported size %zu", size, sizeof(addr));
            return;
        }
        memcpy(&addr, source, size);
    }

    QoreSocket* sock;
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
    int addr_size = 0;
    sockaddr_storage addr = {};
    int rc = -1;
    //! the system error number of a failed operation, recorded on the I/O thread for the requesting thread
    int error_code = 0;
    std::unique_ptr<QoreCaresAddrInfoResolver> resolver;
    std::vector<SocketResolvedAddrInfo> bind_inet_addrs;
    bool bind_inet_resolved = false;
    //! true once the socket is bound and the name is resolved in all address families to hold the port on them
    bool bind_inet_reserving = false;
    //! the bound address, while the name is resolved to hold the port on its other addresses
    SocketResolvedAddrInfo bind_inet_bound;
    //! true if the bound port was assigned by the system
    bool bind_inet_ephemeral = false;
    bool done = false;
    //! The sandbox that governs a bind, resolved on the thread that requests it (the bind runs on an I/O thread)
    SimpleRefHolder<QoreSandboxManager> sandbox_manager;
};

class QoreSocketControllerAcceptReplacePollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerAcceptReplacePollOperation(QoreSocket* sock, SocketSource* source)
            : sock(sock), source(source) {
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        poll_state.reset();
        accepted_socket.reset();
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        if (!accepted_socket) {
            if (!poll_state) {
                poll_state.reset(new SocketAcceptPollState(xsink, qore_socket_private::get(*sock), source));
                if (*xsink || !poll_state) {
                    done = true;
                    return nullptr;
                }
            }

            int rc = poll_state->continuePoll(xsink);
            if (*xsink || rc < 0) {
                poll_state.reset();
                done = true;
                return nullptr;
            }
            if (rc) {
                return getSocketPollInfoHash(xsink, rc);
            }

            assert(dynamic_cast<SocketAcceptPollState*>(poll_state.get()));
            int accepted_fd = reinterpret_cast<SocketAcceptPollState*>(poll_state.get())->getDescriptor();
            poll_state.reset();
            accepted_socket.reset(qore_socket_ops(sock).createAcceptedSocket(accepted_fd));
        }

        qore_socket_private* priv = qore_socket_private::get(*sock);
        qore_socket_private* accepted_priv = qore_socket_private::get(*accepted_socket);
        qore_socket_close_private_from_controller(priv);
        assert(priv->sock == QORE_INVALID_SOCKET);
        priv->sock = accepted_priv->sock.load();
        priv->fd_nonblocking.store(accepted_priv->fd_nonblocking.load(std::memory_order_relaxed),
            std::memory_order_relaxed);
        accepted_priv->sock = QORE_INVALID_SOCKET;
        accepted_socket.reset();
        priv->resetCloseInterrupt();
        rc = 0;
        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return rc;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        if (done) {
            return "done";
        }
        return accepted_socket ? "accept-replace" : "accepting";
    }

private:
    QoreSocket* sock;
    SocketSource* source = nullptr;
    std::unique_ptr<AbstractPollState> poll_state;
    std::unique_ptr<QoreSocket> accepted_socket;
    int rc = -1;
    bool done = false;
};

class QoreSocketPollListPollable : public AbstractPollableIoObjectBase {
public:
    DLLLOCAL explicit QoreSocketPollListPollable(int fd) : fd(fd) {
    }

    DLLLOCAL virtual int getPollableDescriptor() const override {
        return fd;
    }

    DLLLOCAL virtual void closeIo(ExceptionSink*) override {
        // Socket::poll() observes readiness only; it never owns the fd.
    }

private:
    int fd;
};

class QoreSocketPollListReadinessPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketPollListReadinessPollOperation(QoreObject* sock_obj, int events,
            std::shared_ptr<std::atomic<bool>> armed)
            : sock_obj(sock_obj), events(events), armed(std::move(armed)) {
    }

    DLLLOCAL virtual bool goalReached() const override {
        return ready;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        waiting = false;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (ready) {
            return nullptr;
        }
        if (isPollableClosed()) {
            ready = true;
            output_events = SOCK_POLLERR;
            return nullptr;
        }
        if (!waiting) {
            waiting = true;
            return getPollInfo(xsink);
        }
        if (!armed->load(std::memory_order_acquire)) {
            return getPollInfo(xsink);
        }
        if (!ready_events) {
            return getPollInfo(xsink);
        }
        int matched_events = ready_events & (events | SOCK_POLLERR);
        if (!matched_events) {
            return getPollInfo(xsink);
        }
        ready = true;
        output_events = ((matched_events & SOCK_POLLERR) || isPollableClosed())
            ? SOCK_POLLERR
            : (matched_events & events);
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return ready ? output_events : 0;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return ready ? "ready" : "waiting";
    }

    DLLLOCAL virtual void setReadyEvents(int events) override {
        ready_events = events;
    }

private:
    QoreObject* sock_obj;
    int events;
    std::shared_ptr<std::atomic<bool>> armed;
    int ready_events = 0;
    int output_events = 0;
    bool waiting = false;
    bool ready = false;

    DLLLOCAL QoreHashNode* getPollInfo(ExceptionSink* xsink) const {
        ReferenceHolder<QoreHashNode> info(new QoreHashNode(hashdeclSocketPollInfo, xsink), xsink);
        info->setKeyValue("events", events, xsink);
        // a socket deleted while it is polled is kept as it is: it is closed for the poll (qore#7779)
        qore_hash_private::setKeyValueAsStored(**info, "socket", sock_obj->objectRefSelf(), xsink);
        if (*xsink) {
            return nullptr;
        }
        return info.release();
    }

    DLLLOCAL bool isPollableClosed() const {
        if (!sock_obj->isCurrent()) {
            return true;
        }
        ExceptionSink xsink;
        AbstractPollableIoObjectBase* io = static_cast<AbstractPollableIoObjectBase*>(
            sock_obj->getReferencedPrivateData(CID_ABSTRACTPOLLABLEIOOBJECTBASE, &xsink));
        if (xsink) {
            xsink.clear();
            return true;
        }
        if (!io) {
            return true;
        }
        ReferenceHolder<AbstractPollableIoObjectBase> holder(io, &xsink);
        return io->getPollableDescriptor() < 0;
    }
};

class QoreSocketControllerDeferredPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerDeferredPollOperation(QoreSocket* sock, const QoreEncoding* enc,
            bool to_string, bool capture_output, const char* active_state, const char* done_state)
            : sock(sock), enc(enc), to_string(to_string), capture_output(capture_output),
            active_state(active_state), done_state(done_state) {
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        bool close_socket = poll_state && abortNeedsClose(*poll_state);
        poll_state.reset();
        if (close_socket) {
            qore_socket_close_from_controller(sock);
        }
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        if (!poll_state) {
            poll_state.reset(createPollState(xsink));
            if (*xsink || !poll_state) {
                return nullptr;
            }
        }

        int rc = poll_state->continuePoll(xsink);
        if (!rc && capture_output) {
            SimpleRefHolder<BinaryNode> bin(poll_state->takeOutput().get<BinaryNode>());
            if (to_string) {
                size_t len = bin->size();
                char* buf = reinterpret_cast<char*>(bin->giveBuffer());
                char* nbuf = reinterpret_cast<char*>(q_realloc(buf, len + 1));
                if (!nbuf) {
                    // the size read can come from the peer (issue 7417)
                    qore_socket_raise_recv_string_memory_error(xsink, len);
                } else {
                    nbuf[len] = '\0';
                    data = new QoreStringNode(nbuf, len, len + 1, enc);
                }
            } else {
                data = bin.release();
            }
        }
        if (*xsink || rc <= 0) {
            poll_state.reset();
            if (!*xsink) {
                done = true;
            }
            return nullptr;
        }
        return getSocketPollInfoHash(xsink, rc);
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return data ? data->refSelf() : QoreValue();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? done_state : active_state;
    }

protected:
    DLLLOCAL virtual AbstractPollState* createPollState(ExceptionSink* xsink) = 0;
    DLLLOCAL virtual bool abortNeedsClose(const AbstractPollState&) const {
        return false;
    }

    QoreSocket* sock;

private:
    std::unique_ptr<AbstractPollState> poll_state;
    const QoreEncoding* enc;
    bool to_string;
    bool capture_output;
    bool done = false;
    const char* active_state;
    const char* done_state;
    SimpleRefHolder<SimpleValueQoreNode> data;
};

class QoreSocketControllerSendBytesPollOperation : public QoreSocketControllerDeferredPollOperation {
public:
    DLLLOCAL QoreSocketControllerSendBytesPollOperation(QoreSocket* sock, const void* data, size_t size,
            const char* http1_method = nullptr)
            : QoreSocketControllerDeferredPollOperation(sock, sock->getEncoding(), false, false, "sending", "sent"),
            data(new BinaryNode), http1_method(http1_method ? http1_method : "") {
        this->data->append(data, size);
    }

protected:
    DLLLOCAL virtual AbstractPollState* createPollState(ExceptionSink* xsink) override {
        if (!http1_method.empty()) {
            qore_socket_private* priv = qore_socket_private::get(*sock);
            if (priv->h2_session) {
                xsink->raiseException("HTTP2-ERROR",
                    "HTTP/1 message attempted on HTTP/2 connection (Socket::%s)", http1_method.c_str());
                return nullptr;
            }
        }
        return sock->startSend(xsink, reinterpret_cast<const char*>(data->getPtr()), data->size());
    }

    DLLLOCAL virtual bool abortNeedsClose(const AbstractPollState& poll_state) const override {
        const SocketSendPollState& send_state = static_cast<const SocketSendPollState&>(poll_state);
        return send_state.started();
    }

private:
    SimpleRefHolder<BinaryNode> data;
    std::string http1_method;
};

class QoreSocketControllerRecvPollOperation : public QoreSocketControllerDeferredPollOperation {
public:
    enum class Action {
        Recv,
        RecvPacket,
        RecvSome,
        RecvUntilBytes,
    };

    DLLLOCAL QoreSocketControllerRecvPollOperation(QoreSocket* sock, Action action, size_t size,
            bool to_string, const char* active_state, const char* done_state)
            : QoreSocketControllerDeferredPollOperation(sock, sock->getEncoding(), to_string, true,
                active_state, done_state), action(action), size(size) {
    }

    //! @param limit_what if set, the data read is an HTTP section whose size is limited with the maximum header size
    //! of the socket, and this is what it is, for the exception: "header" (qore#6867)
    DLLLOCAL QoreSocketControllerRecvPollOperation(QoreSocket* sock, const char* pattern, size_t pattern_size,
            bool to_string, const char* active_state, const char* done_state, const char* limit_what = nullptr)
            : QoreSocketControllerDeferredPollOperation(sock, sock->getEncoding(), to_string, true,
                active_state, done_state), action(Action::RecvUntilBytes), pattern(pattern, pattern_size),
                limit_what(limit_what) {
    }

protected:
    DLLLOCAL virtual AbstractPollState* createPollState(ExceptionSink* xsink) override {
        switch (action) {
            case Action::Recv:
                return sock->startRecv(xsink, size);
            case Action::RecvPacket:
                return sock->startRecvPacket(xsink);
            case Action::RecvSome:
                return sock->startRecvSome(xsink, size);
            case Action::RecvUntilBytes: {
                std::unique_ptr<AbstractPollState> state(sock->startRecvUntilBytes(xsink, pattern.c_str(),
                    pattern.size()));
                if (state && limit_what
                    && qore_socket_private::limitHttpRead(xsink, state.get(), sock->getMaxHeaderSize(), 0,
                        limit_what)) {
                    return nullptr;
                }
                return state.release();
            }
            default:
                assert(false);
        }
        return nullptr;
    }

    DLLLOCAL virtual bool abortNeedsClose(const AbstractPollState& poll_state) const override {
        switch (action) {
            case Action::Recv:
                return static_cast<const SocketRecvPollState&>(poll_state).mustCloseOnAbort();
            case Action::RecvPacket:
                return static_cast<const SocketRecvPacketPollState&>(poll_state).mustCloseOnAbort();
            case Action::RecvSome:
                return static_cast<const SocketRecvSomePollState&>(poll_state).mustCloseOnAbort();
            case Action::RecvUntilBytes:
                return static_cast<const SocketRecvUntilBytesPollState&>(poll_state).mustCloseOnAbort();
            default:
                assert(false);
        }
        return false;
    }

private:
    Action action;
    size_t size = 0;
    std::string pattern;
    //! if set, what is read is an HTTP section with the size limit of the socket (see the constructor)
    const char* limit_what = nullptr;
};

class QoreSocketControllerReadServerSentEventPollOperation : public SocketPollOperationBase {
public:
    //! Creates the operation
    /** @param sock the socket
        @param alg the decompression algorithm of the stream, or nullptr if it is not compressed
        @param max_event_size the maximum size of an event in bytes; <= 0 means no limit
        @param xsink exception sink
    */
    DLLLOCAL QoreSocketControllerReadServerSentEventPollOperation(QoreSocket* sock, const char* alg,
            int64 max_event_size, ExceptionSink* xsink) : sock(sock), event_data(QCS_UTF8), out(xsink),
            max_event_size(max_event_size) {
        // the decoder is kept on the socket, as decompressed data can remain after the event is read
        qore_socket_private* priv = qore_socket_private::get(*sock);
        if (priv->setupSseDecoder(alg, xsink)) {
            return;
        }
        decoder = priv->sse_decoder.get();
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        bool close_socket = bytes_consumed;
        if (!close_socket && poll_state) {
            if (decoder) {
                assert(dynamic_cast<SocketRecvSomePollState*>(poll_state.get()));
                close_socket = reinterpret_cast<SocketRecvSomePollState*>(poll_state.get())->mustCloseOnAbort();
            } else {
                assert(dynamic_cast<SocketRecvPollState*>(poll_state.get()));
                close_socket = reinterpret_cast<SocketRecvPollState*>(poll_state.get())->mustCloseOnAbort();
            }
        }
        poll_state.reset();
        if (close_socket) {
            qore_socket_close_from_controller(sock);
        }
        done = true;
    }

    DLLLOCAL bool processSseChar(ExceptionSink* xsink, qore_socket_private* priv, char c) {
        if (!qore_socket_exec_process_sse_char(priv, event_data, eol_count, c)) {
            return qore_socket_check_sse_event_size(event_data, max_event_size, xsink) ? true : false;
        }

        out = QoreSocket::parseServerSentEvent(xsink, event_data);
        if (!*xsink && out && out->empty()) {
            // a block without a field is not an event, as no field of it was kept: the next event is read
            out = nullptr;
            event_data.clear();
            eol_count = 0;
            return false;
        }
        if (!*xsink) {
            done = true;
        }
        return true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        qore_socket_private* priv = qore_socket_private::get(*sock);
        while (true) {
            if (decoder) {
                // decompressed data, including any left from the previous event, is processed before reading more
                int c = decoder->next(xsink);
                if (c == -2) {
                    return nullptr;
                }
                if (c >= 0) {
                    if (processSseChar(xsink, priv, static_cast<char>(c))) {
                        return nullptr;
                    }
                    continue;
                }
            }

            if (!poll_state) {
                poll_state.reset(decoder
                    ? sock->startRecvSome(xsink, DEFAULT_SOCKET_BUFSIZE)
                    : sock->startRecv(xsink, 1));
                if (*xsink || !poll_state) {
                    return nullptr;
                }
            }

            int rc = poll_state->continuePoll(xsink);
            if (*xsink) {
                poll_state.reset();
                return nullptr;
            }
            if (rc) {
                return getSocketPollInfoHash(xsink, rc);
            }

            SimpleRefHolder<BinaryNode> data(poll_state->takeOutput().get<BinaryNode>());
            poll_state.reset();
            if (!data || !data->size()) {
                se_closed("Socket", "readServerSentEvent", xsink);
                return nullptr;
            }

            bytes_consumed = true;
            if (decoder) {
                decoder->feed(data->getPtr(), data->size());
                continue;
            }

            char c = *static_cast<const char*>(data->getPtr());
            if (processSseChar(xsink, priv, c)) {
                return nullptr;
            }
        }
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return out.release();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "received" : "reading-sse";
    }

private:
    QoreSocket* sock;
    std::unique_ptr<AbstractPollState> poll_state;
    QoreString event_data;
    mutable ReferenceHolder<QoreHashNode> out;
    //! the decoder of a compressed stream; owned by the socket
    StreamDecoder* decoder = nullptr;
    int64 max_event_size;
    int eol_count = 0;
    bool bytes_consumed = false;
    bool done = false;
};

class QoreSocketControllerConnectPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerConnectPollOperation(QoreSocket* sock, const char* target, bool ssl = false,
            QoreSSLCertificate* cert = nullptr, QoreSSLPrivateKey* pkey = nullptr)
            : sock(sock), target(target), ssl(ssl), cert(cert ? cert->certRefSelf() : nullptr),
            pkey(pkey ? pkey->pkRefSelf() : nullptr),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    }

    DLLLOCAL QoreSocketControllerConnectPollOperation(QoreSocket* sock, const char* host, const char* service,
            int family, int socktype, int protocol, bool ssl = false, QoreSSLCertificate* cert = nullptr,
            QoreSSLPrivateKey* pkey = nullptr)
            : sock(sock), target(host), service(service), connect_target(ConnectTarget::Inet), family(family),
            socktype(socktype), protocol(protocol), ssl(ssl), cert(cert ? cert->certRefSelf() : nullptr),
            pkey(pkey ? pkey->pkRefSelf() : nullptr),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    }

    DLLLOCAL QoreSocketControllerConnectPollOperation(QoreSocket* sock, const char* path, int socktype,
            int protocol, bool ssl = false, QoreSSLCertificate* cert = nullptr, QoreSSLPrivateKey* pkey = nullptr)
            : sock(sock), target(path), connect_target(ConnectTarget::Unix), socktype(socktype),
            protocol(protocol), ssl(ssl), cert(cert ? cert->certRefSelf() : nullptr),
            pkey(pkey ? pkey->pkRefSelf() : nullptr),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        bool close_socket = static_cast<bool>(poll_state);
        poll_state.reset();
        if (close_socket) {
            qore_socket_close_from_controller(sock);
        }
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        while (true) {
            if (!poll_state) {
                poll_state.reset(phase == Phase::Connect ? startConnect(xsink) : startSslConnect(xsink));
                if (*xsink) {
                    return nullptr;
                }
                if (!poll_state) {
                    if (phase == Phase::Connect && ssl) {
                        phase = Phase::Ssl;
                        continue;
                    }
                    done = true;
                    return nullptr;
                }
            }

            int rc = poll_state->continuePoll(xsink);
            if (*xsink || rc < 0) {
                poll_state.reset();
                return nullptr;
            }
            if (!rc) {
                poll_state.reset();
                if (phase == Phase::Connect && ssl) {
                    phase = Phase::Ssl;
                    continue;
                }
                done = true;
                return nullptr;
            }

            if (phase == Phase::Connect) {
                auto* he_state = dynamic_cast<SocketConnectInetHappyEyeballsPollState*>(poll_state.get());
                // Note: deliberately not restricted to dual-family races; RFC 8305 staggers
                // attempts between every address, so a single-family multi-address host needs the
                // extra fds and the stagger timer surfaced here as well, otherwise a non-responding
                // first address stalls the connect for the entire operation budget
                if (he_state && (he_state->getState() == HEBS_RESOLVING
                        || he_state->getState() == HEBS_RACING)) {
                    std::vector<std::pair<int, int>> extra_fds;
                    he_state->getExtraFds(extra_fds);
                    if (he_state->takeFdSetChanged()) {
                        bumpFdGeneration();
                    }
                    QoreHashNode* rv = getSocketPollInfoHash(xsink, he_state->getPrimaryPollEvents(rc),
                        extra_fds);
                    if (rv) {
                        int poll_timeout_ms = he_state->getPollTimeoutMs();
                        if (poll_timeout_ms >= 0) {
                            rv->setKeyValue("poll_timeout_ms", poll_timeout_ms, xsink);
                        }
                    }
                    return rv;
                }
            }

            return getSocketPollInfoHash(xsink, rc);
        }
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        if (done) {
            return ssl ? "ssl-connected" : "connected";
        }
        return phase == Phase::Ssl ? "connecting-ssl" : "connecting";
    }

private:
    enum class Phase {
        Connect,
        Ssl,
    };

    enum class ConnectTarget {
        Auto,
        Inet,
        Unix,
    };

    DLLLOCAL AbstractPollState* startConnect(ExceptionSink* xsink) {
        switch (connect_target) {
            case ConnectTarget::Auto:
                if (const char* p = strrchr(target.c_str(), ':')) {
                    QoreString host(target.c_str(), p - target.c_str());
                    QoreString service(p + 1);
                    if (host.strlen() > 2 && host[0] == '[' && host[host.strlen() - 1] == ']') {
                        host.terminate(host.strlen() - 1);
                        return new SocketConnectInetHappyEyeballsPollState(xsink, qore_socket_private::get(*sock),
                            host.c_str() + 1, service.c_str(), AF_INET6, SOCK_STREAM, 0, *sandbox_manager);
                    }
                    return new SocketConnectInetHappyEyeballsPollState(xsink, qore_socket_private::get(*sock),
                        host.c_str(), service.c_str(), AF_UNSPEC, SOCK_STREAM, 0, *sandbox_manager);
                }
#ifndef _Q_WINDOWS
                return new SocketConnectUnixPollState(xsink, qore_socket_private::get(*sock), target.c_str(),
                    SOCK_STREAM, 0, *sandbox_manager);
#else
                missing_function_error("Socket::startConnect(<UNIX socket file>)", "UNIX_FILEMGT", xsink);
                return nullptr;
#endif
            case ConnectTarget::Inet:
                return new SocketConnectInetHappyEyeballsPollState(xsink, qore_socket_private::get(*sock),
                    target.c_str(), service.c_str(), family, socktype, protocol, *sandbox_manager);
            case ConnectTarget::Unix:
#ifndef _Q_WINDOWS
                return new SocketConnectUnixPollState(xsink, qore_socket_private::get(*sock), target.c_str(),
                    socktype, protocol, *sandbox_manager);
#else
                missing_function_error("Socket::startConnect(<UNIX socket file>)", "UNIX_FILEMGT", xsink);
                return nullptr;
#endif
            default:
                assert(false);
        }
        return nullptr;
    }

    DLLLOCAL AbstractPollState* startSslConnect(ExceptionSink* xsink) {
        return sock->startSslConnect(xsink, *cert, *pkey);
    }

    QoreSocket* sock;
    std::unique_ptr<AbstractPollState> poll_state;
    std::string target;
    std::string service;
    ConnectTarget connect_target = ConnectTarget::Auto;
    int family = Q_AF_UNSPEC;
    int socktype = Q_SOCK_STREAM;
    int protocol = 0;
    Phase phase = Phase::Connect;
    bool ssl = false;
    SimpleRefHolder<QoreSSLCertificate> cert;
    SimpleRefHolder<QoreSSLPrivateKey> pkey;
    SimpleRefHolder<QoreSandboxManager> sandbox_manager;
    bool done = false;
};

class QoreSocketControllerSslUpgradePollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerSslUpgradePollOperation(QoreSocket* sock, bool server,
            QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey)
            : sock(sock), server(server), cert(cert ? cert->certRefSelf() : nullptr),
            pkey(pkey ? pkey->pkRefSelf() : nullptr) {
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        bool close_socket = static_cast<bool>(poll_state);
        poll_state.reset();
        if (close_socket) {
            qore_socket_close_from_controller(sock);
        }
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        if (!poll_state) {
            qore_socket_private* priv = qore_socket_private::get(*sock);
            if (priv->sock == QORE_INVALID_SOCKET) {
                se_not_open("Socket", server ? "upgradeServerToSSL" : "upgradeClientToSSL", xsink);
                return nullptr;
            }
            if (priv->ssl) {
                done = true;
                return nullptr;
            }

            poll_state.reset(server
                ? sock->startSslAccept(xsink, *cert, *pkey)
                : sock->startSslConnect(xsink, *cert, *pkey));
            if (*xsink || !poll_state) {
                return nullptr;
            }
        }

        int rc = poll_state->continuePoll(xsink);
        if (*xsink || rc <= 0) {
            poll_state.reset();
            if (!*xsink) {
                done = true;
            }
            return nullptr;
        }
        return getSocketPollInfoHash(xsink, rc);
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        if (done) {
            return "ssl-upgraded";
        }
        return server ? "upgrading-server-ssl" : "upgrading-client-ssl";
    }

private:
    QoreSocket* sock;
    bool server;
    SimpleRefHolder<QoreSSLCertificate> cert;
    SimpleRefHolder<QoreSSLPrivateKey> pkey;
    std::unique_ptr<AbstractPollState> poll_state;
    bool done = false;
};

class QoreSocketControllerSslShutdownPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerSslShutdownPollOperation(QoreSocket* sock) : sock(sock) {
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        poll_state.reset();
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        if (!poll_state) {
            qore_socket_private* priv = qore_socket_private::get(*sock);
            if (priv->sock == QORE_INVALID_SOCKET || !priv->ssl) {
                done = true;
                return nullptr;
            }
            poll_state.reset(new SocketShutdownSslPollState(xsink, priv));
            if (*xsink || !poll_state) {
                return nullptr;
            }
        }

        int rc = poll_state->continuePoll(xsink);
        if (*xsink || rc <= 0) {
            poll_state.reset();
            if (!*xsink) {
                done = true;
            }
            return nullptr;
        }
        return getSocketPollInfoHash(xsink, rc);
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "ssl-shutdown" : "shutting-down-ssl";
    }

private:
    QoreSocket* sock;
    std::unique_ptr<AbstractPollState> poll_state;
    bool done = false;
};

class QoreSocketControllerSendInputStreamPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerSendInputStreamPollOperation(ExceptionSink* xsink, QoreSocket* sock,
            InputStream* input_stream, int64 size, int timeout_ms)
            : sock(sock), input_stream(input_stream), size(size), timeout_ms(timeout_ms) {
        if (!input_stream->isIoThreadSafe()) {
            xsink->raiseException("SOCKET-SEND-ERROR", "InputStream is not I/O thread safe");
            return;
        }

        stream_fd = qore_input_stream_pollable_descriptor(input_stream, "SOCKET-SEND-ERROR", xsink);
        if (*xsink) {
            return;
        }
        is_pollable = stream_fd >= 0;
    }

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            poll_state.reset();
            if (input_stream) {
                stream_claim.release(*input_stream, xsink);
            }
            input_stream = nullptr;
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return phase == Phase::Done;
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        if (input_stream) {
            stream_claim.release(*input_stream, xsink);
        }
        input_stream = nullptr;
        current_chunk = nullptr;
        poll_state.reset();
        if (socket_data_sent || bytes_sent > 0) {
            qore_socket_close_from_controller(sock);
        }
        phase = Phase::Error;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        QoreHashNode* rv = continuePollIntern(xsink);
        // a failed operation releases the stream in the thread that holds it, as the stream cannot be
        // released from another thread
        if ((*xsink || phase == Phase::Error) && input_stream) {
            // the error of the operation is reported; an error releasing the stream cannot be handled further
            ExceptionSink release_xsink;
            stream_claim.release(*input_stream, &release_xsink);
            release_xsink.clear();
            input_stream = nullptr;
        }
        return rv;
    }

private:
    //! Continues the operation; see continuePoll()
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink) {
        if (stream_claim.startClaim()) {
            if (input_stream) {
                stream_claim.claim(*input_stream, xsink);
                if (*xsink) {
                    phase = Phase::Error;
                    return nullptr;
                }
            }
        }

        qore_socket_private* priv = qore_socket_private::get(*sock);
        if (!priv->isOpen()) {
            se_not_open("Socket", "send", xsink);
            phase = Phase::Error;
            return nullptr;
        }
        if (checkTimeout(xsink)) {
            return nullptr;
        }

        unsigned loop = 0;
        while (true) {
            switch (phase) {
                case Phase::ReadChunk: {
                    if (size >= 0 && bytes_sent >= size) {
                        complete(xsink);
                        return nullptr;
                    }

                    int64 chunk_size = getNextChunkSize();
                    if (chunk_size <= 0) {
                        complete(xsink);
                        return nullptr;
                    }

                    if (is_pollable) {
                        assert(stream_fd >= 0);
                        int poll_rv = qore_socket_poll_fd_now(stream_fd, POLLIN, "SOCKET-SEND-ERROR", "stream",
                            xsink);
                        if (poll_rv < 0) {
                            phase = Phase::Error;
                            return nullptr;
                        }
                        if (!poll_rv) {
                            return getPollInfo(xsink, SOCK_POLLIN, true);
                        }

                        SimpleRefHolder<BinaryNode> chunk(new BinaryNode);
                        chunk->preallocate(chunk_size);
                        int64 count = input_stream->readNonBlock(
                            const_cast<void*>(chunk->getPtr()), chunk_size, xsink);
                        if (*xsink) {
                            phase = Phase::Error;
                            return nullptr;
                        }
                        if (count <= 0) {
                            if (size >= 0) {
                                xsink->raiseException("SOCKET-SEND-ERROR", "Unexpected end of stream");
                                phase = Phase::Error;
                                return nullptr;
                            }
                            complete(xsink);
                            return nullptr;
                        }
                        chunk->setSize(count);
                        current_chunk = chunk.release();
                        clearTimeout();
                    } else {
                        current_chunk = input_stream->readHelper(chunk_size, xsink);
                        if (*xsink) {
                            phase = Phase::Error;
                            return nullptr;
                        }
                        if (!current_chunk) {
                            if (size >= 0) {
                                xsink->raiseException("SOCKET-SEND-ERROR", "Unexpected end of stream");
                                phase = Phase::Error;
                                return nullptr;
                            }
                            complete(xsink);
                            return nullptr;
                        }
                        clearTimeout();
                    }

                    phase = Phase::SendChunk;
                    continue;
                }

                case Phase::SendChunk: {
                    if (!poll_state) {
                        poll_state.reset(sock->startSend(xsink,
                            reinterpret_cast<const char*>(current_chunk->getPtr()), current_chunk->size()));
                        if (*xsink || !poll_state) {
                            phase = Phase::Error;
                            return nullptr;
                        }
                    }

                    SocketSendPollState* send_state = static_cast<SocketSendPollState*>(poll_state.get());
                    size_t sent_before = send_state->getBytesSent();
                    int rc = poll_state->continuePoll(xsink);
                    socket_data_sent |= send_state->started();
                    if (*xsink) {
                        phase = Phase::Error;
                        poll_state.reset();
                        return nullptr;
                    }
                    if (send_state->getBytesSent() > sent_before) {
                        socket_data_sent = true;
                        clearTimeout();
                    }
                    if (rc) {
                        return getPollInfo(xsink, rc);
                    }

                    poll_state.reset();
                    bytes_sent += current_chunk->size();
                    qore_socket_private::get(*sock)->do_data_event(
                        QORE_EVENT_SOCKET_DATA_SENT, QORE_SOURCE_SOCKET, **current_chunk);
                    current_chunk = nullptr;
                    // the next chunk is processed when the operation continues, as the current one is done
                    phase = Phase::ReadChunk;
                    if (++loop >= max_nonblock_ops && (size < 0 || bytes_sent < size)) {
                        return getPollInfo(xsink, SOCK_POLLOUT);
                    }
                    continue;
                }

                case Phase::Done:
                case Phase::Error:
                    return nullptr;
            }
        }
    }

public:
    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (phase) {
            case Phase::ReadChunk: return "reading-chunk";
            case Phase::SendChunk: return "sending-chunk";
            case Phase::Done: return "done";
            case Phase::Error: return "error";
            default: return "unknown";
        }
    }

private:
    enum class Phase { ReadChunk, SendChunk, Done, Error };

    DLLLOCAL QoreHashNode* getPollInfo(ExceptionSink* xsink, int events, bool stream_wait = false) {
        int64 poll_timeout_ms = -1;
        if (timeout_ms >= 0) {
            // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
            int64 now_ms = q_get_monotonic_us() / 1000;
            if (!wait_deadline_ms) {
                wait_deadline_ms = now_ms + timeout_ms;
            }
            poll_timeout_ms = wait_deadline_ms - now_ms;
            if (poll_timeout_ms < 0) {
                poll_timeout_ms = 0;
            }
        }

        QoreHashNode* raw_info = nullptr;
        if (stream_wait && is_pollable && stream_fd >= 0) {
            std::vector<std::pair<int, int>> extra_fds{{stream_fd, SOCK_POLLIN}};
            raw_info = getSocketPollInfoHash(xsink, 0, extra_fds);
        } else {
            raw_info = getSocketPollInfoHash(xsink, events);
        }
        if (!raw_info) {
            return nullptr;
        }
        ReferenceHolder<QoreHashNode> info(raw_info, xsink);
        if (poll_timeout_ms >= 0) {
            info->setKeyValue("poll_timeout_ms", poll_timeout_ms, xsink);
        }
        return info.release();
    }

    DLLLOCAL int64 getNextChunkSize() const {
        if (size < 0) {
            return DEFAULT_SOCKET_BUFSIZE;
        }
        return QORE_MIN(size - bytes_sent, (int64)DEFAULT_SOCKET_BUFSIZE);
    }

    DLLLOCAL void complete(ExceptionSink* xsink) {
        if (input_stream) {
            stream_claim.release(*input_stream, xsink);
            if (*xsink) {
                phase = Phase::Error;
                return;
            }
        }
        input_stream = nullptr;
        phase = Phase::Done;
    }

    DLLLOCAL bool checkTimeout(ExceptionSink* xsink) {
        if (wait_deadline_ms <= 0) {
            return false;
        }
        // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
        int64 now_ms = q_get_monotonic_us() / 1000;
        if (now_ms < wait_deadline_ms) {
            return false;
        }
        xsink->raiseException("SOCKET-TIMEOUT", "socket operation timed out");
        phase = Phase::Error;
        return true;
    }

    DLLLOCAL void clearTimeout() {
        wait_deadline_ms = 0;
    }

    QoreSocket* sock;
    std::unique_ptr<AbstractPollState> poll_state;
    SimpleRefHolder<InputStream> input_stream;
    int64 size = -1;
    int64 bytes_sent = 0;
    int timeout_ms = -1;
    int64 wait_deadline_ms = 0;
    int stream_fd = -1;
    bool is_pollable = true;
    PollOperationStreamClaim stream_claim;
    bool socket_data_sent = false;
    Phase phase = Phase::ReadChunk;
    SimpleRefHolder<BinaryNode> current_chunk;
};

class QoreSocketControllerRecvOutputStreamPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerRecvOutputStreamPollOperation(ExceptionSink* xsink, QoreSocket* sock,
            OutputStream* output_stream, int64 size, int timeout_ms)
            : sock(sock), output_stream(output_stream), size(size), timeout_ms(timeout_ms) {
        if (!output_stream->isIoThreadSafe()) {
            xsink->raiseException("SOCKET-RECV-ERROR", "OutputStream is not I/O thread safe");
            return;
        }

        output_fd = qore_output_stream_pollable_descriptor(output_stream, "SOCKET-RECV-ERROR", xsink);
        if (*xsink) {
            return;
        }
        is_pollable = output_fd >= 0;
    }

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            poll_state.reset();
            if (output_stream) {
                stream_claim.release(*output_stream, xsink);
            }
            output_stream = nullptr;
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return phase == Phase::Done;
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        if (output_stream) {
            stream_claim.release(*output_stream, xsink);
        }
        bool close_socket = bytes_received > 0 || current_chunk;
        output_stream = nullptr;
        current_chunk = nullptr;
        poll_state.reset();
        if (close_socket) {
            qore_socket_close_from_controller(sock);
        }
        phase = Phase::Error;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        QoreHashNode* rv = continuePollIntern(xsink);
        // a failed operation releases the stream in the thread that holds it, as the stream cannot be
        // released from another thread
        if ((*xsink || phase == Phase::Error) && output_stream) {
            // the error of the operation is reported; an error releasing the stream cannot be handled further
            ExceptionSink release_xsink;
            stream_claim.release(*output_stream, &release_xsink);
            release_xsink.clear();
            output_stream = nullptr;
        }
        return rv;
    }

private:
    //! Continues the operation; see continuePoll()
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink) {
        if (stream_claim.startClaim()) {
            if (output_stream) {
                stream_claim.claim(*output_stream, xsink);
                if (*xsink) {
                    phase = Phase::Error;
                    return nullptr;
                }
            }
        }

        qore_socket_private* priv = qore_socket_private::get(*sock);
        if (phase == Phase::RecvChunk && size < 0 && bytes_received > 0 && !priv->isOpen()) {
            complete(xsink);
            return nullptr;
        }
        if (!priv->isOpen()) {
            se_not_open("Socket", "recv", xsink);
            phase = Phase::Error;
            return nullptr;
        }
        if (checkTimeout(xsink)) {
            return nullptr;
        }

        unsigned loop = 0;
        while (true) {
            switch (phase) {
                case Phase::RecvChunk: {
                    if (size >= 0 && bytes_received >= size) {
                        complete(xsink);
                        return nullptr;
                    }

                    int64 chunk_size = getNextChunkSize();
                    if (chunk_size <= 0) {
                        complete(xsink);
                        return nullptr;
                    }

                    if (!poll_state) {
                        poll_state.reset(sock->startRecvSome(xsink, static_cast<size_t>(chunk_size)));
                        if (*xsink || !poll_state) {
                            phase = Phase::Error;
                            return nullptr;
                        }
                    }

                    int rc = poll_state->continuePoll(xsink);
                    if (*xsink) {
                        phase = Phase::Error;
                        poll_state.reset();
                        return nullptr;
                    }
                    if (rc) {
                        return getPollInfo(xsink, rc);
                    }

                    SimpleRefHolder<BinaryNode> chunk(poll_state->takeOutput().get<BinaryNode>());
                    poll_state.reset();
                    if (!chunk || !chunk->size()) {
                        if (size >= 0) {
                            xsink->raiseException("SOCKET-RECV-ERROR", "Unexpected end of stream");
                            phase = Phase::Error;
                            return nullptr;
                        }
                        complete(xsink);
                        return nullptr;
                    }

                    bytes_received += chunk->size();
                    qore_socket_private::get(*sock)->do_data_event(
                        QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **chunk);
                    current_chunk = chunk.release();
                    write_offset = 0;
                    clearTimeout();
                    phase = Phase::WriteChunk;
                    continue;
                }

                case Phase::WriteChunk: {
                    while (write_offset < current_chunk->size()) {
                        if (is_pollable) {
                            assert(output_fd >= 0);
                            int poll_rv = qore_socket_poll_fd_now(output_fd, POLLOUT, "SOCKET-RECV-ERROR",
                                "output stream", xsink);
                            if (poll_rv < 0) {
                                phase = Phase::Error;
                                return nullptr;
                            }
                            if (!poll_rv) {
                                return getPollInfo(xsink, SOCK_POLLIN, true);
                            }
                        }

                        const char* ptr = reinterpret_cast<const char*>(current_chunk->getPtr()) + write_offset;
                        size_t remaining = current_chunk->size() - write_offset;
                        int64 written = output_stream->writeNonBlock(ptr, remaining, xsink);
                        if (*xsink || written < 0) {
                            phase = Phase::Error;
                            return nullptr;
                        }
                        if (!written) {
                            return getPollInfo(xsink, SOCK_POLLIN, true);
                        }

                        write_offset += static_cast<size_t>(written);
                        clearTimeout();
                        if (++loop >= max_nonblock_ops && write_offset < current_chunk->size()) {
                            return getPollInfo(xsink, SOCK_POLLIN, true);
                        }
                    }

                    current_chunk = nullptr;
                    write_offset = 0;
                    // the next chunk is processed when the operation continues, as the current one is done
                    phase = Phase::RecvChunk;
                    if (++loop >= max_nonblock_ops && (size < 0 || bytes_received < size)) {
                        return getPollInfo(xsink, SOCK_POLLIN);
                    }
                    continue;
                }

                case Phase::Done:
                case Phase::Error:
                    return nullptr;
            }
        }
    }

public:
    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (phase) {
            case Phase::RecvChunk: return "receiving-chunk";
            case Phase::WriteChunk: return "writing-chunk";
            case Phase::Done: return "done";
            case Phase::Error: return "error";
            default: return "unknown";
        }
    }

private:
    enum class Phase { RecvChunk, WriteChunk, Done, Error };

    DLLLOCAL QoreHashNode* getPollInfo(ExceptionSink* xsink, int events, bool output_wait = false) {
        int64 poll_timeout_ms = -1;
        if (timeout_ms >= 0) {
            // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
            int64 now_ms = q_get_monotonic_us() / 1000;
            if (!wait_deadline_ms) {
                wait_deadline_ms = now_ms + timeout_ms;
            }
            poll_timeout_ms = wait_deadline_ms - now_ms;
            if (poll_timeout_ms < 0) {
                poll_timeout_ms = 0;
            }
        }

        QoreHashNode* raw_info = nullptr;
        if (output_wait && is_pollable && output_fd >= 0) {
            std::vector<std::pair<int, int>> extra_fds{{output_fd, SOCK_POLLOUT}};
            raw_info = getSocketPollInfoHash(xsink, 0, extra_fds);
        } else {
            raw_info = getSocketPollInfoHash(xsink, events);
        }
        if (!raw_info) {
            return nullptr;
        }
        ReferenceHolder<QoreHashNode> info(raw_info, xsink);
        if (poll_timeout_ms >= 0) {
            info->setKeyValue("poll_timeout_ms", poll_timeout_ms, xsink);
        }
        return info.release();
    }

    DLLLOCAL int64 getNextChunkSize() const {
        if (size < 0) {
            return DEFAULT_SOCKET_BUFSIZE;
        }
        return QORE_MIN(size - bytes_received, (int64)DEFAULT_SOCKET_BUFSIZE);
    }

    DLLLOCAL void complete(ExceptionSink* xsink) {
        if (output_stream) {
            stream_claim.release(*output_stream, xsink);
            if (*xsink) {
                phase = Phase::Error;
                return;
            }
        }
        output_stream = nullptr;
        phase = Phase::Done;
    }

    DLLLOCAL bool checkTimeout(ExceptionSink* xsink) {
        if (wait_deadline_ms <= 0) {
            return false;
        }
        // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
        int64 now_ms = q_get_monotonic_us() / 1000;
        if (now_ms < wait_deadline_ms) {
            return false;
        }
        xsink->raiseException("SOCKET-TIMEOUT", "socket operation timed out");
        phase = Phase::Error;
        return true;
    }

    DLLLOCAL void clearTimeout() {
        wait_deadline_ms = 0;
    }

    QoreSocket* sock;
    std::unique_ptr<AbstractPollState> poll_state;
    SimpleRefHolder<OutputStream> output_stream;
    int64 size = -1;
    int64 bytes_received = 0;
    int timeout_ms = -1;
    int64 wait_deadline_ms = 0;
    int output_fd = -1;
    bool is_pollable = true;
    PollOperationStreamClaim stream_claim;
    Phase phase = Phase::RecvChunk;
    SimpleRefHolder<BinaryNode> current_chunk;
    size_t write_offset = 0;
};

class QoreSocketControllerAcceptPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerAcceptPollOperation(AbstractPollState* poll_state) : poll_state(poll_state) {
    }

    DLLLOCAL QoreSocketControllerAcceptPollOperation(QoreSocket* sock, SocketSource* source)
            : sock(sock), source(source) {
    }

    DLLLOCAL QoreSocketControllerAcceptPollOperation(QoreSocket* sock, SocketSource* source, bool ssl,
            QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey)
            : sock(sock), source(source), ssl(ssl), cert(cert ? cert->certRefSelf() : nullptr),
            pkey(pkey ? pkey->pkRefSelf() : nullptr) {
    }

    DLLLOCAL ~QoreSocketControllerAcceptPollOperation() {
        poll_state.reset();
        discardAcceptedPollable();
    }

    DLLLOCAL virtual bool goalReached() const override {
        return state == SPS_ACCEPTED;
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        poll_state.reset();
        discardAcceptedPollable(xsink);
        accepted_socket.reset();
        state = SPS_NONE;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        while (true) {
            if (!poll_state) {
                if (state == SPS_ACCEPTING) {
                    if (!sock) {
                        return nullptr;
                    }
                    poll_state.reset(new SocketAcceptPollState(xsink, qore_socket_private::get(*sock), source));
                } else if (state == SPS_ACCEPTING_SSL) {
                    assert(accepted_socket);
                    poll_state.reset(accepted_socket->startSslAccept(xsink, *cert, *pkey));
                } else {
                    return nullptr;
                }
                if (*xsink || !poll_state) {
                    state = SPS_NONE;
                    return nullptr;
                }
            }

            int rc = poll_state->continuePoll(xsink);
            if (*xsink || rc < 0) {
                poll_state.reset();
                state = SPS_NONE;
                return nullptr;
            }
            if (!rc) {
                if (state == SPS_ACCEPTING) {
                    assert(dynamic_cast<SocketAcceptPollState*>(poll_state.get()));
                    int descriptor = reinterpret_cast<SocketAcceptPollState*>(poll_state.get())->getDescriptor();
                    poll_state.reset();
                    accept_completed = true;
                    accepted_socket.reset(qore_socket_ops(sock).createAcceptedSocket(descriptor));
                    if (ssl) {
                        state = SPS_ACCEPTING_SSL;
                        bumpFdGeneration();
                        continue;
                    }
                } else {
                    poll_state.reset();
                    discardAcceptedPollable(xsink);
                }
                state = SPS_ACCEPTED;
                return nullptr;
            }
            return state == SPS_ACCEPTING_SSL
                ? getAcceptedSocketPollInfoHash(xsink, rc)
                : getSocketPollInfoHash(xsink, rc);
        }
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return static_cast<bool>(accepted_socket);
    }

    DLLLOCAL QoreSocket* releaseAcceptedSocket() {
        return accepted_socket.release();
    }

    DLLLOCAL bool hasAcceptedConnection() const {
        return accept_completed;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (state) {
            case SPS_ACCEPTING:
                return "accepting";
            case SPS_ACCEPTING_SSL:
                return "accepting-ssl";
            case SPS_ACCEPTED:
                return "accepted";
            default:
                return "aborted";
        }
    }

private:
    DLLLOCAL QoreHashNode* getAcceptedSocketPollInfoHash(ExceptionSink* xsink, int events) {
        ReferenceHolder<QoreHashNode> info(new QoreHashNode(hashdeclSocketPollInfo, xsink), xsink);
        info->setKeyValue("events", events, xsink);
        if (!accepted_pollable_obj) {
            accepted_pollable_obj = new QoreObject(QC_ABSTRACTPOLLABLEIOOBJECTBASE, getProgram(),
                new QoreSocketControllerPollable(accepted_socket.get()));
        }
        info->setKeyValue("socket", accepted_pollable_obj->objectRefSelf(), xsink);
        return info.release();
    }

    DLLLOCAL void discardAcceptedPollable(ExceptionSink* xsink = nullptr) {
        if (!accepted_pollable_obj) {
            return;
        }
        ExceptionSink local_xsink;
        accepted_pollable_obj->deref(xsink ? xsink : &local_xsink);
        if (local_xsink) {
            local_xsink.clear();
        }
        accepted_pollable_obj = nullptr;
    }

    QoreSocket* sock = nullptr;
    SocketSource* source = nullptr;
    mutable std::unique_ptr<QoreSocket> accepted_socket;
    std::unique_ptr<AbstractPollState> poll_state;
    QoreObject* accepted_pollable_obj = nullptr;
    int state = SPS_ACCEPTING;
    bool ssl = false;
    SimpleRefHolder<QoreSSLCertificate> cert;
    SimpleRefHolder<QoreSSLPrivateKey> pkey;
    bool accept_completed = false;
};

class QoreSocketControllerHttp2EnqueuePollOperation : public SocketPollOperationBase {
public:
    enum class Action {
        PushPromise,
        Response,
        ConnectResponse,
        Request,
        Cancel,
        StreamData,
        Trailers,
    };

    DLLLOCAL QoreSocketControllerHttp2EnqueuePollOperation(QoreSocket* sock, Action action,
            int32_t stream_id, const char* path, const QoreHashNode* headers)
            : sock(sock), action(action), stream_id(stream_id), path(path ? path : "") {
        setHeaders(header_map, headers);
    }

    DLLLOCAL QoreSocketControllerHttp2EnqueuePollOperation(QoreSocket* sock, Action action,
            int32_t stream_id, int status_code, const QoreHashNode* headers, const void* body_ptr = nullptr,
            size_t body_len = 0)
            : sock(sock), action(action), stream_id(stream_id), status_code(status_code) {
        setHeaders(header_map, headers);
        if (body_ptr && body_len) {
            body = new BinaryNode;
            body->append(body_ptr, body_len);
        }
    }

    DLLLOCAL QoreSocketControllerHttp2EnqueuePollOperation(QoreSocket* sock, const QoreHashNode* headers,
            const void* body_ptr, size_t body_len, bool streaming, ExceptionSink* xsink)
            : sock(sock), action(Action::Request), streaming(streaming) {
        qore_get_http2_request_headers(headers, method, path, request_headers, xsink);
        if (body_ptr && body_len) {
            body = new BinaryNode;
            body->append(body_ptr, body_len);
        }
    }

    DLLLOCAL QoreSocketControllerHttp2EnqueuePollOperation(QoreSocket* sock, int32_t stream_id,
            const BinaryNode* data, bool end_stream)
            : sock(sock), action(Action::StreamData), stream_id(stream_id), end_stream(end_stream) {
        if (data && data->size()) {
            body = new BinaryNode;
            body->append(data->getPtr(), data->size());
        }
    }

    DLLLOCAL QoreSocketControllerHttp2EnqueuePollOperation(QoreSocket* sock, Action action,
            int32_t stream_id)
            : sock(sock), action(action), stream_id(stream_id) {
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        output = -1;
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        qore_socket_private* priv = qore_socket_private::get(*sock);
        Http2SessionPtr h2_ref = priv->h2_session.get();
        Http2Session* h2 = h2_ref.get();
        if (!h2) {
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
                    streaming);
                break;
            }

            case Action::Cancel:
                output = h2->submitRstStream(stream_id, NGHTTP2_CANCEL, xsink);
                break;

            case Action::StreamData: {
                const void* ptr = body ? body->getPtr() : nullptr;
                size_t len = body ? body->size() : 0;
                int rv = h2->sendStreamData(stream_id, ptr, len, end_stream, xsink);
                if (rv > 0 && !*xsink) {
                    xsink->raiseException("HTTP2-FLOW-CONTROL", "stream %d buffer full: data dropped", stream_id);
                    output = -1;
                } else {
                    output = rv;
                }
                break;
            }

            case Action::Trailers:
                output = h2->submitTrailers(stream_id, header_map, xsink);
                break;
        }

        if (!*xsink && output >= 0) {
            wakeIoThread(xsink);
        }
        if (*xsink) {
            output = -1;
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
    DLLLOCAL static void setHeaders(qore_http_header_pairs_t& out, const QoreHashNode* headers) {
        qore_get_http_header_pairs(headers, out);
    }

    QoreSocket* sock;
    Action action;
    int32_t stream_id = 0;
    int status_code = 0;
    std::string method;
    std::string path;
    qore_http_header_pairs_t header_map;
    std::vector<std::pair<std::string, std::string>> request_headers;
    SimpleRefHolder<BinaryNode> body;
    bool end_stream = false;
    bool streaming = false;
    int64 output = -1;
    bool done = false;
};

class QoreSocketControllerHttp2StreamDataPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerHttp2StreamDataPollOperation(QoreSocket* sock, int32_t stream_id,
            size_t max_bytes)
            : sock(sock), stream_id(stream_id), max_bytes(max_bytes) {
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

        qore_socket_private* priv = qore_socket_private::get(*sock);
        Http2SessionPtr h2_ref = priv->h2_session.get();
        Http2Session* h2 = h2_ref.get();
        if (!h2) {
            xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
            done = true;
            return nullptr;
        }

        bool credit_due;
        data = h2->takeStreamData(stream_id, max_bytes, xsink, true, &credit_due);
        // the stream credit granted for the data taken (issue #5820) is sent by the session's poll operation, which
        // the wake-up runs again
        if (credit_due) {
            h2->sendStreamCredit(qore_socket_async_io_route_key(priv));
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
    QoreSocket* sock;
    SimpleRefHolder<BinaryNode> data;
    int32_t stream_id;
    size_t max_bytes;
    bool done = false;
};

class QoreSocketControllerHttp2StreamStatePollOperation : public SocketPollOperationBase {
public:
    enum class Action {
        Closed,
        RemoteClosed,
    };

    DLLLOCAL QoreSocketControllerHttp2StreamStatePollOperation(QoreSocket* sock, int32_t stream_id,
            Action action)
            : sock(sock), stream_id(stream_id), action(action) {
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

        qore_socket_private* priv = qore_socket_private::get(*sock);
        Http2SessionPtr h2_ref = priv->h2_session.get();
        Http2Session* h2 = h2_ref.get();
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
    QoreSocket* sock;
    int32_t stream_id;
    Action action;
    bool output = true;
    bool done = false;
};

class QoreSocketControllerTlsStatePollOperation : public SocketPollOperationBase {
public:
    enum class Action {
        GetCipherName,
        GetCipherVersion,
        IsSecure,
        SetAlpnProtocols,
        ClearAlpnProtocols,
        GetAlpnProtocol,
        IsHttp2,
        VerifyPeerCertificate,
        GetRemoteCertificate,
    };

    DLLLOCAL QoreSocketControllerTlsStatePollOperation(QoreSocket* sock, Action action)
            : sock(sock), action(action) {
    }

    DLLLOCAL QoreSocketControllerTlsStatePollOperation(QoreSocket* sock, std::vector<std::string>&& protocols)
            : sock(sock), action(Action::SetAlpnProtocols), protocols(std::move(protocols)) {
    }

    DLLLOCAL ~QoreSocketControllerTlsStatePollOperation() override {
        ExceptionSink xsink;
        output.discard(&xsink);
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

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink*) override {
        if (done) {
            return nullptr;
        }

        qore_socket_private* priv = qore_socket_private::get(*sock);
        qore_socket_private::SslRef ssl = priv->getSsl();
        switch (action) {
            case Action::GetCipherName:
                // other threads read the cipher from the cache until the TLS state changes
                priv->cacheTlsCipher();
                setStringValue(ssl ? ssl->getCipherName() : nullptr);
                break;

            case Action::GetCipherVersion:
                priv->cacheTlsCipher();
                setStringValue(ssl ? ssl->getCipherVersion() : nullptr);
                break;

            case Action::IsSecure:
                output = static_cast<bool>(ssl);
                break;

            case Action::SetAlpnProtocols:
                priv->alpn_protocols = protocols;
                output = 0;
                break;

            case Action::ClearAlpnProtocols:
                priv->alpn_protocols.clear();
                output = 0;
                break;

            case Action::GetAlpnProtocol:
                setAlpnValue(priv);
                break;

            case Action::IsHttp2:
                output = ssl ? ssl->isHttp2() : false;
                break;

            case Action::VerifyPeerCertificate:
                output = ssl ? static_cast<int64>(ssl->verifyPeerCertificate()) : static_cast<int64>(-1);
                break;

            case Action::GetRemoteCertificate:
                if (priv->remote_cert) {
                    priv->remote_cert->ref();
                    output = priv->remote_cert;
                }
                break;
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
            case Action::SetAlpnProtocols:
            case Action::ClearAlpnProtocols:
            case Action::VerifyPeerCertificate:
                return static_cast<int64>(-1);
            case Action::GetCipherName:
            case Action::GetCipherVersion:
            case Action::GetAlpnProtocol:
            case Action::GetRemoteCertificate:
                return QoreValue();
        }
        return QoreValue();
    }

    DLLLOCAL void setStringValue(const char* str) {
        if (str && *str) {
            output = new QoreStringNode(str);
        }
    }

    DLLLOCAL void setAlpnValue(qore_socket_private* priv) {
        qore_socket_private::SslRef ssl = priv->getSsl();
        if (!ssl) {
            return;
        }
        std::string proto = ssl->getAlpnProtocol();
        if (!proto.empty()) {
            output = new QoreStringNode(proto.c_str());
        }
    }

    QoreSocket* sock;
    QoreValue output;
    Action action;
    std::vector<std::string> protocols;
    bool done = false;
};

static QoreHashNode* qore_socket_exec_poll_operation(QoreObject* sock_obj, AbstractPollableIoObjectBase* pollable,
        QoreObject* op_obj, int timeout_ms, const char* owner_name, ExceptionSink* xsink,
        QoreHashNode** ex_out = nullptr) {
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

    const std::string& socket_hash = pollable->getIoIdentityHash();

    std::string owner("QoreSocket::sync:");
    owner += owner_name;
    owner += ':';
    owner += socket_hash;

    std::string key("QoreSocket::sync:");
    key += owner_name;
    key += ':';
    key += socket_hash;
    // Several synchronous callers can delegate work for the same socket at the
    // same time; keep the cache key unique.  The controller runs the operation
    // on the I/O thread of the socket's other operations whatever its key: a
    // socket wrapper routes with the key of the Socket object wrapping the
    // socket (if any; see AsyncIoRoutedPollable).
    key += ':';
    key += std::to_string(++qore_socket_sync_exec_seq);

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
        qore_socket_raise_poll_result_exception(ex.get<const QoreHashNode>(), xsink);
        return nullptr;
    }
    return result.release();
}

bool qore_socket_raise_pending_cancel(const char* op, ExceptionSink* xsink) {
#ifdef DEBUG
    // a test holds the thread here, so that it is cancelled after the close ended its operation (see
    // dbg_hold_socket_cancel_conversion())
    qore_dbg_socket_cancel_conversion();
#endif
    return qore_check_cancel(xsink, op);
}

void qore_socket_raise_canceled(const char* mname, ExceptionSink* xsink) {
    if (qore_socket_raise_pending_cancel(mname, xsink)) {
        return;
    }
    xsink->raiseException("SOCKET-CLOSED", "the operation of Socket::%s() was canceled before it completed; a close "
        "of the socket by another thread cancels it", mname);
}

static QoreValue qore_socket_exec_poll(QoreSocket* s, SocketPollOperationBase* poller, int timeout_ms,
        const char* owner_name, const char* goal, ExceptionSink* xsink, QoreHashNode** ex_out = nullptr) {
    ReferenceHolder<SocketPollOperationBase> poller_holder(poller, xsink);
    if (*xsink) {
        return QoreValue();
    }

    QoreSocketControllerPollable* pollable = new QoreSocketControllerPollable(s);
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

    ReferenceHolder<QoreHashNode> result(
        qore_socket_exec_poll_operation(*sock_obj, pollable, *op_obj, timeout_ms, owner_name, xsink, ex_out),
        xsink);
    if (*xsink) {
        return QoreValue();
    }
    // a send, a receive, a connect, a TLS upgrade or a TLS shutdown that a close canceled while it waited has a result
    // without an exception: it must not return as if it had completed (the waits, whose callers handle a canceled
    // result themselves, return as before)
    if (result && result->getKeyValue("canceled").getAsBool() && !poller->goalReached()
            && (!strcmp(goal, "send") || !strcmp(goal, "received") || !strcmp(goal, "connected")
                || !strcmp(goal, "ssl-connected") || !strcmp(goal, "ssl-upgraded")
                || !strcmp(goal, "ssl-shutdown"))) {
        qore_socket_raise_canceled(owner_name, xsink);
        return QoreValue();
    }
    return poller->getOutput();
}

static QoreStringNode* qore_socket_exec_tls_state_string(QoreSocket* s,
        QoreSocketControllerTlsStatePollOperation::Action action, const char* owner_name, ExceptionSink* xsink) {
    // the cipher can only change with the socket's TLS state, so it is read on the socket's I/O thread once per
    // state (see qore_socket_private::tls_state_gen)
    if (action == QoreSocketControllerTlsStatePollOperation::Action::GetCipherName
            || action == QoreSocketControllerTlsStatePollOperation::Action::GetCipherVersion) {
        bool found;
        QoreStringNode* cached = qore_socket_private::get(*s)->getCachedTlsCipher(
            action == QoreSocketControllerTlsStatePollOperation::Action::GetCipherVersion, found);
        if (found) {
            return cached;
        }
    }
    ValueHolder rv(qore_socket_exec_poll(s, new QoreSocketControllerTlsStatePollOperation(s, action), -1,
        owner_name, "tls-state", xsink), xsink);
    if (*xsink || rv->isNothing()) {
        return nullptr;
    }
    return rv->take<QoreStringNode>();
}

static bool qore_socket_exec_tls_state_bool(QoreSocket* s,
        QoreSocketControllerTlsStatePollOperation::Action action, const char* owner_name, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_exec_poll(s, new QoreSocketControllerTlsStatePollOperation(s, action), -1,
        owner_name, "tls-state", xsink), xsink);
    return *xsink ? false : rv->getAsBool();
}

static int64 qore_socket_exec_tls_state_int(QoreSocket* s,
        QoreSocketControllerTlsStatePollOperation::Action action, const char* owner_name, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_exec_poll(s, new QoreSocketControllerTlsStatePollOperation(s, action), -1,
        owner_name, "tls-state", xsink), xsink);
    return *xsink ? -1 : rv->getAsBigInt();
}

static QoreObject* qore_socket_exec_tls_state_object(QoreSocket* s,
        QoreSocketControllerTlsStatePollOperation::Action action, const char* owner_name, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_exec_poll(s, new QoreSocketControllerTlsStatePollOperation(s, action), -1,
        owner_name, "tls-state", xsink), xsink);
    if (*xsink || rv->isNothing()) {
        return nullptr;
    }
    return rv->take<QoreObject>();
}

static int qore_socket_exec_tls_state_no_output(QoreSocket* s, QoreSocketControllerTlsStatePollOperation* poller,
        const char* owner_name, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_exec_poll(s, poller, -1, owner_name, "tls-state", xsink), xsink);
    return *xsink ? -1 : 0;
}

static int64 qore_socket_exec_http2_enqueue_int(QoreSocket* s,
        QoreSocketControllerHttp2EnqueuePollOperation* poller, const char* owner_name, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_exec_poll(s, poller, -1, owner_name, "done", xsink), xsink);
    if (*xsink) {
        return -1;
    }
    return rv->isNothing() ? -1 : rv->getAsBigInt();
}

static BinaryNode* qore_socket_exec_http2_stream_data(QoreSocket* s,
        QoreSocketControllerHttp2StreamDataPollOperation* poller, int32_t stream_id, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_exec_poll(s, poller, -1, "readHttp2StreamData", "http2-stream-data", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (rv->isNothing()) {
        return nullptr;
    }
    if (rv->getType() != NT_BINARY) {
        xsink->raiseException("HTTP2-ERROR", "unexpected %s value reading HTTP/2 stream data",
            rv->getFullTypeName());
        return nullptr;
    }
    return rv.release().get<BinaryNode>();
}

static bool qore_socket_exec_http2_stream_state(QoreSocket* s,
        QoreSocketControllerHttp2StreamStatePollOperation* poller, const char* owner_name, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_exec_poll(s, poller, -1, owner_name, "http2-stream-state", xsink), xsink);
    if (*xsink || rv->isNothing()) {
        return true;
    }
    return rv->getAsBool();
}

static QoreSocket* qore_socket_exec_accept_socket(QoreSocket* s, SocketSource* source, int timeout_ms,
        ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return nullptr;
    }

    QoreSocketControllerAcceptPollOperation* accept_poller = new QoreSocketControllerAcceptPollOperation(s, source);
    ReferenceHolder<SocketPollOperationBase> poller_holder(accept_poller, xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreSocketControllerPollable* pollable = new QoreSocketControllerPollable(s);
    ReferenceHolder<QoreObject> sock_obj(new QoreObject(QC_ABSTRACTPOLLABLEIOOBJECTBASE, getProgram(), pollable),
        xsink);
    ReferenceHolder<QoreObject> op_obj(new QoreObject(QC_SOCKETPOLLOPERATION, getProgram(), *poller_holder),
        xsink);
    poller_holder->setSelf(*op_obj);
    poller_holder.release();

    if (!*xsink) {
        qore_poll_op_set_member(op_obj, "sock", (*sock_obj)->objectRefSelf(), xsink);
        qore_poll_op_set_member(op_obj, "goal", new QoreStringNode("accepted"), xsink);
    }
    if (*xsink) {
        return nullptr;
    }

    QoreHashNode* ex = nullptr;
    ReferenceHolder<QoreHashNode> result(qore_socket_exec_poll_operation(*sock_obj, pollable, *op_obj, timeout_ms,
        "accept", xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (ex_holder) {
        if (qore_socket_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            return nullptr;
        }
        qore_socket_raise_poll_result_exception(*ex_holder, xsink);
        return nullptr;
    }

    QoreSocket* rv = accept_poller->releaseAcceptedSocket();
    // an accept that ended without a connection (canceled by a close) while the thread is cancelled reports the
    // cancellation
    if (!rv && !qore_socket_raise_pending_cancel("accept", xsink)) {
        xsink->raiseException("SOCKET-ACCEPT-ERROR",
            "async accept operation did not return an accepted socket");
    }
    return rv;
}

static QoreSocket* qore_socket_exec_accept_ssl_socket(QoreSocket* s, SocketSource* source, int timeout_ms,
        QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey, ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return nullptr;
    }

    QoreSocketControllerAcceptPollOperation* accept_poller = new QoreSocketControllerAcceptPollOperation(s, source,
        true, cert, pkey);
    ReferenceHolder<SocketPollOperationBase> poller_holder(accept_poller, xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreSocketControllerPollable* pollable = new QoreSocketControllerPollable(s);
    ReferenceHolder<QoreObject> sock_obj(new QoreObject(QC_ABSTRACTPOLLABLEIOOBJECTBASE, getProgram(), pollable),
        xsink);
    ReferenceHolder<QoreObject> op_obj(new QoreObject(QC_SOCKETPOLLOPERATION, getProgram(), *poller_holder),
        xsink);
    poller_holder->setSelf(*op_obj);
    poller_holder.release();

    if (!*xsink) {
        qore_poll_op_set_member(op_obj, "sock", (*sock_obj)->objectRefSelf(), xsink);
        qore_poll_op_set_member(op_obj, "goal", new QoreStringNode("accept-ssl"), xsink);
    }
    if (*xsink) {
        return nullptr;
    }

    QoreHashNode* ex = nullptr;
    ReferenceHolder<QoreHashNode> result(qore_socket_exec_poll_operation(*sock_obj, pollable, *op_obj, timeout_ms,
        "acceptSSL", xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (ex_holder) {
        if (qore_socket_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")
                && !accept_poller->hasAcceptedConnection()) {
            return nullptr;
        }
        qore_socket_raise_poll_result_exception(*ex_holder, xsink);
        return nullptr;
    }

    QoreSocket* rv = accept_poller->releaseAcceptedSocket();
    // an accept that ended without a connection (canceled by a close) while the thread is cancelled reports the
    // cancellation
    if (!rv && !qore_socket_raise_pending_cancel("acceptSSL", xsink)) {
        xsink->raiseException("SOCKET-ACCEPT-ERROR",
            "async acceptSSL operation did not return an accepted socket");
    }
    return rv;
}

QoreSocket* qore_socket_ops::createAcceptedSocketImpl(QoreSocket* b, int descriptor) {
    QoreSocket* s = new QoreSocket(descriptor, b->priv->sfamily, b->priv->stype, b->priv->sprot, b->priv->enc);
    // accepted with qore_accept_nonblock()
    s->priv->fd_nonblocking.store(true, std::memory_order_relaxed);
    if (!b->priv->socketname.empty()) {
        s->priv->socketname = b->priv->socketname;
    }

    // a mode that the listening socket does not set stays unset (qore#8721)
    s->priv->copySslVerifySettings(*b->priv);
    if (b->priv->ssl_capture_remote_cert) {
        s->priv->ssl_capture_remote_cert = true;
    }
    if (!b->priv->alpn_protocols.empty()) {
        s->priv->alpn_protocols = b->priv->alpn_protocols;
    }
    s->priv->ssl_ca_file = b->priv->ssl_ca_file;
    s->priv->ssl_ca_path = b->priv->ssl_ca_path;
    s->priv->setSslTrustStore(b->priv->ssl_trust_store);
    s->priv->setSslCaTrustStore(b->priv->ssl_ca_trust_store, b->priv->ssl_ca_file_read.c_str(),
        b->priv->ssl_ca_path_read.c_str());
    // the placement of the fields of the HTTP messages read (qore#6761)
    s->priv->http_fields_at_top_level.store(b->priv->http_fields_at_top_level.load(std::memory_order_relaxed),
        std::memory_order_relaxed);
    return s;
}

static int qore_socket_exec_send_bytes(QoreSocket* s, const void* data, size_t size, int timeout_ms,
        ExceptionSink* xsink, int source = QORE_SOURCE_SOCKET, const char* http1_method = nullptr) {
    if (!size) {
        return 0;
    }

    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_SEND);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(s,
        new QoreSocketControllerSendBytesPollOperation(s, data, size, http1_method),
        timeout_ms, "send", "send", xsink), xsink);
    if (*xsink) {
        return -1;
    }
    if (source > 0) {
        priv->do_data_event(QORE_EVENT_SOCKET_DATA_SENT, source, data, size);
    }
    return 0;
}

static int qore_socket_exec_send_bytes_no_exception(QoreSocket* s, const void* data, size_t size, int timeout_ms) {
    ExceptionSink xsink;
    int rc = qore_socket_exec_send_bytes(s, data, size, timeout_ms, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

static BinaryNode* qore_socket_exec_recv_binary(QoreSocket* s, qore_offset_t size, int timeout_ms,
        ExceptionSink* xsink, int source = QORE_SOURCE_SOCKET) {
    if (size > std::numeric_limits<size_t>::max()) {
        xsink->raiseException("SOCKET-RECV-ERROR",
            "requested receive size " QLLD " exceeds the maximum supported size",
            static_cast<int64>(size));
        return nullptr;
    }

    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_RECV);
    if (!io_guard) {
        return nullptr;
    }

    ValueHolder result(qore_socket_exec_poll(s,
        new QoreSocketControllerRecvPollOperation(s,
            size > 0 ? QoreSocketControllerRecvPollOperation::Action::Recv
                : QoreSocketControllerRecvPollOperation::Action::RecvPacket,
            size > 0 ? static_cast<size_t>(size) : 0, false, "receiving", "received"),
        timeout_ms, "recv", "received", xsink), xsink);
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

    BinaryNode* bin = result.release().get<BinaryNode>();
    if (source > 0) {
        priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, source, *bin);
    }
    return bin;
}

struct QoreSocketInputStreamRefGuard {
    QoreSocketInputStreamRefGuard(InputStream* is, ExceptionSink* xsink) : is(is), xsink(xsink) {
        this->is->ref();
    }

    ~QoreSocketInputStreamRefGuard() {
        is->deref(xsink);
    }

private:
    InputStream* is;
    ExceptionSink* xsink;
};

struct QoreSocketOutputStreamRefGuard {
    QoreSocketOutputStreamRefGuard(OutputStream* os, ExceptionSink* xsink) : os(os), xsink(xsink) {
        this->os->ref();
    }

    ~QoreSocketOutputStreamRefGuard() {
        os->deref(xsink);
    }

private:
    OutputStream* os;
    ExceptionSink* xsink;
};

static int qore_socket_exec_send_input_stream_poll(QoreSocket* s, InputStream* is, int64 size, int timeout_ms,
        ExceptionSink* xsink) {
    if (!size) {
        return 0;
    }
    if (!is->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-SEND-ERROR", "InputStream is not I/O thread safe");
        return -1;
    }

    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_SEND);
    if (!io_guard) {
        return -1;
    }

    QoreSocketInputStreamRefGuard caller_ref(is, xsink);
    is->ref();
    ReferenceHolder<SocketPollOperationBase> poller(
        new QoreSocketControllerSendInputStreamPollOperation(xsink, s, is, size, timeout_ms), xsink);
    if (*xsink) {
        return -1;
    }

    is->unassignThread(xsink);
    if (*xsink) {
        return -1;
    }

    ValueHolder result(qore_socket_exec_poll(s, poller.release(), -1, "send", "send", xsink), xsink);
    if (!*xsink) {
        is->reassignThread(xsink);
    } else {
        ExceptionSink reassign_xsink;
        is->reassignThread(&reassign_xsink);
        if (reassign_xsink) {
            reassign_xsink.clear();
        }
    }
    return *xsink ? -1 : 0;
}

static int qore_socket_exec_recv_output_stream_poll(QoreSocket* s, OutputStream* os, int64 size, int timeout_ms,
        ExceptionSink* xsink) {
    if (!size) {
        return 0;
    }
    if (!os->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-RECV-ERROR", "OutputStream is not I/O thread safe");
        return -1;
    }

    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_RECV);
    if (!io_guard) {
        return -1;
    }

    QoreSocketOutputStreamRefGuard caller_ref(os, xsink);
    os->ref();
    ReferenceHolder<SocketPollOperationBase> poller(
        new QoreSocketControllerRecvOutputStreamPollOperation(xsink, s, os, size, timeout_ms), xsink);
    if (*xsink) {
        return -1;
    }

    os->unassignThread(xsink);
    if (*xsink) {
        return -1;
    }

    ValueHolder result(qore_socket_exec_poll(s, poller.release(), -1, "recv", "received", xsink), xsink);
    if (!*xsink) {
        os->reassignThread(xsink);
    } else {
        ExceptionSink reassign_xsink;
        os->reassignThread(&reassign_xsink);
        if (reassign_xsink) {
            reassign_xsink.clear();
        }
    }
    return *xsink ? -1 : 0;
}

static QoreStringNode* qore_socket_exec_recv_string(QoreSocket* s, qore_offset_t size, int timeout_ms,
        ExceptionSink* xsink, int source = QORE_SOURCE_SOCKET) {
    if (size > std::numeric_limits<size_t>::max()) {
        xsink->raiseException("SOCKET-RECV-ERROR",
            "requested receive size " QLLD " exceeds the maximum supported size",
            static_cast<int64>(size));
        return nullptr;
    }

    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_RECV);
    if (!io_guard) {
        return nullptr;
    }

    ValueHolder result(qore_socket_exec_poll(s,
        new QoreSocketControllerRecvPollOperation(s,
            size > 0 ? QoreSocketControllerRecvPollOperation::Action::Recv
                : QoreSocketControllerRecvPollOperation::Action::RecvPacket,
            size > 0 ? static_cast<size_t>(size) : 0, true, "receiving", "received"),
        timeout_ms, "recv", "received", xsink), xsink);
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

    // note: the value can be held in inline short string storage, which has no QoreStringNode; the
    // node value helper materializes such values so that a reference can be returned to the caller
    QoreStringNodeValueHelper str_helper(*result);
    QoreStringNode* str = str_helper.getReferencedValue();
    if (source > 0) {
        priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, source, *str);
    }
    return str;
}

static QoreStringNode* qore_socket_exec_recv_until_string(QoreSocket* s, const char* pattern, size_t pattern_size,
        int timeout_ms, const char* owner_name, ExceptionSink* xsink, const char* limit_what = nullptr) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_RECV);
    if (!io_guard) {
        return nullptr;
    }

    ValueHolder result(qore_socket_exec_poll(s,
        new QoreSocketControllerRecvPollOperation(s, pattern, pattern_size, true, "receiving", "received",
            limit_what), timeout_ms, owner_name, "received", xsink), xsink);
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
    // note: the value can be held in inline short string storage, which has no QoreStringNode; the
    // node value helper materializes such values so that a reference can be returned to the caller
    return QoreStringNodeValueHelper(*result).getReferencedValue();
}

static bool qore_socket_exec_is_data_available(QoreSocket* s, int timeout_ms, ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_RECV);
    if (!io_guard) {
        return false;
    }

    QoreHashNode* ex = nullptr;
    ValueHolder result(qore_socket_exec_poll(s,
        new QoreSocketControllerDataAvailablePollOperation(s),
        timeout_ms, "isDataAvailable", "isDataAvailable", xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return false;
    }
    if (ex_holder) {
        if (qore_socket_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            return false;
        }
        qore_socket_raise_poll_result_exception(*ex_holder, xsink);
        return false;
    }
    return result->getAsBool();
}

static unsigned qore_socket_exec_readiness_direction(int events) {
    unsigned direction = 0;
    if (events & SOCK_POLLIN) {
        direction |= NB_RECV;
    }
    if (events & SOCK_POLLOUT) {
        direction |= NB_SEND;
    }
    return direction;
}

static int qore_socket_exec_wait_readiness(QoreSocket* s, int timeout_ms, int events, const char* owner_name,
        const char* waiting_state, const char* ready_state, ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    unsigned direction = qore_socket_exec_readiness_direction(events);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, direction);
    if (direction && !io_guard) {
        return -1;
    }

    QoreHashNode* ex = nullptr;
    ValueHolder result(qore_socket_exec_poll(s,
        new QoreSocketControllerReadinessPollOperation(s, events, owner_name, waiting_state, ready_state),
        timeout_ms, owner_name, ready_state, xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return -1;
    }
    if (ex_holder) {
        if (qore_socket_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            return 0;
        }
        qore_socket_raise_poll_result_exception(*ex_holder, xsink);
        return -1;
    }
    return result->getAsBool() ? 1 : 0;
}

static int qore_socket_get_setup_rc(const QoreValue result, ExceptionSink* xsink) {
    if (result.isNothing()) {
        return -1;
    }
    if (result.getType() != NT_INT) {
        xsink->raiseException("SOCKET-SETUP-ERROR",
            "expected integer return code from async setup operation, got '%s'", result.getFullTypeName());
        return -1;
    }
    int64 rc = result.getAsBigInt();
    if (rc < std::numeric_limits<int>::min() || rc > std::numeric_limits<int>::max()) {
        xsink->raiseException("SOCKET-SETUP-ERROR", "invalid return code from async setup operation: " QLLD, rc);
        return -1;
    }
    return static_cast<int>(rc);
}

static int qore_socket_exec_setup(QoreSocket* s, QoreSocketControllerSetupPollOperation* poller,
        const char* owner_name, ExceptionSink* xsink) {
    ReferenceHolder<SocketPollOperationBase> poller_holder(poller, xsink);
    if (*xsink) {
        return -1;
    }

    bool config_action = poller->isConfigAction();
    // the SSL actions reconfigure the live SSL object: a thread that is not on an I/O execution path leaves them to
    // the controller (they still skip the ownership guard below, as every config action does)
    bool inline_config = config_action && (poller->isThreadSafeConfigAction() || SocketSyncPoll::onIoExecutionPath());

    // Config actions never block: each completes in a single continuePoll() call -- one
    // setsockopt()/getsockopt() or private-data update, all under the socket's mutex, which is the lock every
    // operation of the controller on this socket takes too -- and never waits for socket readiness, which is why
    // they skip the async I/O guard taken below.  Driving one inline therefore does exactly what the controller
    // would do minus the cross-thread hop (two thread switches), on any thread: that also keeps the sync config
    // APIs usable from async I/O execution paths instead of tripping assertNotOnIoThread() in
    // qore_socket_exec_poll_operation().
    //
    // Mirrors qore_socket_object_exec_setup(); libqore owns socket safety, so no caller
    // has to know which thread it is running on.
    if (inline_config) {
        // config actions always return nullptr from continuePoll(); hold it anyway
        ReferenceHolder<QoreHashNode> unused(poller->continuePoll(xsink), xsink);
        if (*xsink) {
            return -1;
        }
        return qore_socket_get_setup_rc(poller->getOutput(), xsink);
    }

    if (!config_action) {
        qore_socket_private* priv = qore_socket_private::get(*s);
        QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
        if (!io_guard) {
            return -1;
        }

        ValueHolder result(qore_socket_exec_poll(s, poller_holder.release(), -1, owner_name, "done", xsink), xsink);
        if (*xsink) {
            return -1;
        }
        return qore_socket_get_setup_rc(*result, xsink);
    }

    ValueHolder result(qore_socket_exec_poll(s, poller_holder.release(), -1, owner_name, "done", xsink), xsink);
    if (*xsink) {
        return -1;
    }
    return qore_socket_get_setup_rc(*result, xsink);
}

//! Runs a setup operation that reports errors with a return code and the error number instead of an exception
/** The operation runs on an I/O thread, whose error number the calling thread cannot see, so the error number that
    the operation recorded is set in the calling thread when the operation fails.
*/
static int qore_socket_exec_setup_no_exception(QoreSocket* s, QoreSocketControllerSetupPollOperation* poller,
        const char* owner_name) {
    ExceptionSink xsink;
    // keep the operation to read its error number after it has run
    poller->ref();
    ReferenceHolder<QoreSocketControllerSetupPollOperation> poller_holder(poller, &xsink);
    int rc = qore_socket_exec_setup(s, poller, owner_name, &xsink);
    if (xsink || rc < 0) {
        int err = poller->getErrorCode();
        poller_holder = nullptr;
        bool failed = xsink;
        xsink.clear();
        sock_set_raw_error(err);
        return failed ? -1 : rc;
    }
    return rc;
}

static QoreHashNode* qore_socket_get_addr_info_from_output(const QoreValue output, const char* err,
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

    std::string socketname;
    QoreValue socketname_value = h->getKeyValue("socketname");
    // note: these values can be held in inline short string storage, which has no QoreStringNode,
    // so the data helper must be used to read the bytes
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

static QoreHashNode* qore_socket_exec_address_info(QoreSocket* s,
        QoreSocketControllerAddressInfoPollOperation::Action action, bool host_lookup, const char* owner_name,
        const char* err, ExceptionSink* xsink) {
    QoreSocketControllerAddressInfoPollOperation* poller = new QoreSocketControllerAddressInfoPollOperation(s,
        action, host_lookup);

    ValueHolder result(qore_socket_exec_poll(s,
        poller, -1, owner_name, "done", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    return qore_socket_get_addr_info_from_output(*result, err, xsink);
}

static int qore_socket_exec_accept_replace(QoreSocket* s, SocketSource* source, int timeout_ms,
        ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    QoreHashNode* ex = nullptr;
    ValueHolder result(qore_socket_exec_poll(s,
        new QoreSocketControllerAcceptReplacePollOperation(s, source),
        timeout_ms, "acceptAndReplace", "done", xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return -1;
    }
    if (ex_holder) {
        if (qore_socket_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            return QSE_TIMEOUT;
        }
        qore_socket_raise_poll_result_exception(*ex_holder, xsink);
        return -1;
    }
    if (result->isNothing()) {
        // the operation was canceled: a timeout has an exception
        qore_socket_raise_canceled("acceptAndReplace", xsink);
        return -1;
    }
    return static_cast<int>(result->getAsBigInt());
}

int qore_socket_exec_close_private(qore_socket_private* priv) {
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

    ReferenceHolder<QoreSocketControllerPollable> pollable(
        new QoreSocketControllerPollable(priv, !qore_on_async_io_thread()), &xsink);
    int rc = ctrl->close(*pollable, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

static int qore_socket_exec_close(QoreSocket* s) {
    return qore_socket_exec_close_private(qore_socket_private::get(*s));
}

//! Raises an exception and returns -1 if the socket has an HTTP/2 session, on which no HTTP/1 message may be sent
/** The session is read through its holder (H2SessionHolder), which any thread may read, so the check needs no
    controller round trip
*/
static int qore_socket_check_http1_allowed(QoreSocket* s, const char* mname, ExceptionSink* xsink) {
    if (qore_socket_private::get(*s)->h2_session) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/1 message attempted on HTTP/2 connection (Socket::%s)", mname);
        return -1;
    }
    return 0;
}

static int qore_socket_exec_send_http_message(QoreSocket* s, QoreHashNode* info,
        const char* method, const char* path, const char* http_version, const QoreHashNode* headers,
        const void* data, size_t size, const QoreStringNode* body_event, int source, int timeout_ms,
        ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_SEND);
    if (!io_guard) {
        return -1;
    }

    if (qore_socket_check_http1_allowed(s, "sendHTTPMessage", xsink)) {
        return -1;
    }

    // the header values are written to the message as C strings, which would be cut at a NUL character
    if (q_check_http_header_values(headers, "SOCKET-SEND-ERROR", xsink)) {
        return -1;
    }

    QoreString hdr(s->getEncoding());
    priv->getSendHttpMessageHeaders(hdr, info, method, path, http_version, headers, size, source);

    SimpleRefHolder<BinaryNode> msg(new BinaryNode());
    msg->append(hdr.c_str(), hdr.size());
    if (size && data) {
        msg->append(data, size);
    }

    int rc = qore_socket_exec_send_bytes(s, msg->getPtr(), msg->size(), timeout_ms, xsink, -1,
        "sendHTTPMessage");
    if (!rc && size && data) {
        if (body_event) {
            priv->do_data_event(QORE_EVENT_SOCKET_DATA_SENT, source, *body_event);
        } else {
            priv->do_data_event(QORE_EVENT_SOCKET_DATA_SENT, source, data, size);
        }
    }
    return rc;
}

static int qore_socket_exec_send_http_response(QoreSocket* s, QoreHashNode* info,
        int code, const char* desc, const char* http_version, const QoreHashNode* headers,
        const void* data, size_t size, const QoreStringNode* body_event, int source, int timeout_ms,
        ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "sendHTTPResponse", xsink);
    if (*xsink) {
        return -1;
    }

    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard send_guard(*priv, xsink, NB_SEND);
    if (!send_guard) {
        return -1;
    }

    if (qore_socket_check_http1_allowed(s, "sendHTTPResponse", xsink)) {
        return -1;
    }

    // the header values are written to the message as C strings, which would be cut at a NUL character
    if (q_check_http_header_values(headers, "SOCKET-SEND-ERROR", xsink)) {
        return -1;
    }

    QoreString hdr(s->getEncoding());
    hdr.sprintf("HTTP/%s %03d %s", http_version, code, desc);
    if (info) {
        info->setKeyValue("response-uri", new QoreStringNode(hdr), nullptr);
    }
    priv->getSendHttpMessageHeadersCommon(hdr, info, headers, size, source);

    SimpleRefHolder<BinaryNode> msg(new BinaryNode());
    msg->append(hdr.c_str(), hdr.size());
    if (size && data) {
        msg->append(data, size);
    }

    int rc = qore_socket_exec_send_bytes(s, msg->getPtr(), msg->size(), timeout_ms, xsink, -1,
        "sendHTTPResponse");
    if (!rc && size && data) {
        if (body_event) {
            priv->do_data_event(QORE_EVENT_SOCKET_DATA_SENT, source, *body_event);
        } else {
            priv->do_data_event(QORE_EVENT_SOCKET_DATA_SENT, source, data, size);
        }
    }
    return rc;
}

static int qore_socket_exec_send_http_chunked_headers(QoreSocket* s, QoreHashNode* info,
        const char* method, const char* path, const char* http_version, const QoreHashNode* headers,
        int source, int timeout_ms, ExceptionSink* xsink) {
    if (qore_socket_check_http1_allowed(s, "sendHTTPMessageWithCallback", xsink)) {
        return -1;
    }

    // the header values are written to the message as C strings, which would be cut at a NUL character
    if (q_check_http_header_values(headers, "SOCKET-SEND-ERROR", xsink)) {
        return -1;
    }

    QoreString hdr(s->getEncoding());
    hdr.sprintf("%s %s HTTP/%s", method, path && path[0] ? path : "/", http_version);
    if (info) {
        info->setKeyValue("request-uri", new QoreStringNode(hdr), nullptr);
    }
    qore_socket_private::get(*s)->getSendHttpMessageHeadersCommon(hdr, info, headers, 0, source, false, true);
    return qore_socket_exec_send_bytes(s, hdr.c_str(), hdr.size(), timeout_ms, xsink, -1,
        "sendHTTPMessageWithCallback");
}

static void qore_socket_exec_set_http_chunk_prefix(QoreString& prefix, size_t size) {
    prefix.sprintf(QLLX "\r\n", static_cast<unsigned long long>(size));
}

static int qore_socket_exec_send_http_chunked_body_trailer(QoreSocket* s, const QoreHashNode* trailer,
        int source, int timeout_ms, ExceptionSink* xsink) {
    // the values are written to the message as C strings, which would be cut at a NUL character
    if (q_check_http_header_values(trailer, "SOCKET-SEND-ERROR", xsink)) {
        return -1;
    }
    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_SEND);
    if (!io_guard) {
        return -1;
    }

    QoreString hdr(s->getEncoding());
    hdr.concat("0\r\n");
    qore_socket_private::do_headers(hdr, trailer, 0, false);

    int rc = qore_socket_exec_send_bytes(s, hdr.c_str(), hdr.size(), timeout_ms, xsink, -1);
    if (!rc && trailer) {
        priv->do_header_event(QORE_EVENT_HTTP_FOOTERS_SENT, source, *trailer);
    }
    return rc;
}

static bool qore_socket_exec_check_send_aborted(QoreSocket* s, bool* aborted, ExceptionSink* xsink) {
    if (!aborted) {
        return false;
    }

    bool data_available = qore_socket_exec_is_data_available(s, 0, xsink);
    if (data_available || *xsink) {
        *aborted = true;
        return true;
    }
    return false;
}

static bool qore_socket_exec_try_clear_send_error_as_aborted(QoreSocket* s, bool* aborted, ExceptionSink* xsink) {
    if (!aborted || !*xsink) {
        return false;
    }

    ExceptionSink aborted_xsink;
    bool data_available = qore_socket_exec_is_data_available(s, 0, &aborted_xsink);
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

static int qore_socket_exec_send_http_chunked_body_callback(QoreSocket* s,
        const ResolvedCallReferenceNode* send_callback, int source, int timeout_ms, bool* aborted,
        ExceptionSink* xsink) {
    assert(!aborted || !(*aborted));

    unsigned cancel_check = 0;
    while (true) {
        if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "socket chunked callback send")) {
            return -1;
        }

        if (qore_socket_exec_check_send_aborted(s, aborted, xsink)) {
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
        // note: a string value can be held in inline short string storage, which has no
        // QoreStringNode; the node value helper materializes such values, and the holder keeps the
        // node alive for as long as "data" and "body_event" are used below
        SimpleRefHolder<QoreStringNode> str_holder;

        switch (res->getType()) {
            case NT_STRING: {
                str_holder = QoreStringNodeValueHelper(*res).getReferencedValue();
                const QoreStringNode* str = *str_holder;
                if (str->empty()) {
                    done = true;
                    break;
                }
                data = str->c_str();
                size = str->size();
                body_event = str;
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
                if (qore_socket_exec_send_http_chunked_body_trailer(s, res->get<const QoreHashNode>(), source,
                        timeout_ms, xsink)
                        && !qore_socket_exec_try_clear_send_error_as_aborted(s, aborted, xsink)) {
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
            if (qore_socket_exec_send_bytes(s, "0\r\n\r\n", 5, timeout_ms, xsink, -1)
                    && !qore_socket_exec_try_clear_send_error_as_aborted(s, aborted, xsink)) {
                return -1;
            }
            return 0;
        }

        QoreString prefix;
        qore_socket_exec_set_http_chunk_prefix(prefix, size);
        if (qore_socket_exec_send_bytes(s, prefix.c_str(), prefix.size(), timeout_ms, xsink, -1)
                || qore_socket_exec_send_bytes(s, data, size, timeout_ms, xsink, -1)
                || qore_socket_exec_send_bytes(s, "\r\n", 2, timeout_ms, xsink, -1)) {
            return qore_socket_exec_try_clear_send_error_as_aborted(s, aborted, xsink) ? 0 : -1;
        }

        if (body_event) {
            qore_socket_private::get(*s)->do_data_event(QORE_EVENT_HTTP_CHUNKED_DATA_SENT, source, *body_event);
        } else {
            qore_socket_private::get(*s)->do_data_event(QORE_EVENT_HTTP_CHUNKED_DATA_SENT, source, data, size);
        }
    }
}

static int qore_socket_exec_send_http_message_callback(QoreSocket* s, QoreHashNode* info,
        const char* method, const char* path, const char* http_version, const QoreHashNode* headers,
        const ResolvedCallReferenceNode* send_callback, int source, int timeout_ms, bool* aborted,
        ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_SEND);
    if (!io_guard) {
        return -1;
    }

    if (qore_socket_exec_send_http_chunked_headers(s, info, method, path, http_version, headers, source,
            timeout_ms, xsink)) {
        return -1;
    }
    return qore_socket_exec_send_http_chunked_body_callback(s, send_callback, source, timeout_ms, aborted, xsink);
}

class QoreSocketControllerReadHttpHeaderPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerReadHttpHeaderPollOperation(QoreSocket* sock, int source)
            : sock(sock), out(nullptr), source(source) {
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        bool close_socket = bytes_consumed;
        if (!close_socket && poll_state) {
            assert(dynamic_cast<SocketRecvUntilBytesPollState*>(poll_state.get()));
            close_socket = reinterpret_cast<SocketRecvUntilBytesPollState*>(poll_state.get())->mustCloseOnAbort();
        }
        poll_state.reset();
        if (close_socket) {
            qore_socket_close_from_controller(sock);
        }
        out = nullptr;
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        if (!poll_state) {
            // the rest of a chunked body that was not read to its end would be taken for the header (issue 7417)
            if (qore_socket_private::get(*sock)->checkHttpChunkedBodyFinished(xsink)) {
                done = true;
                return nullptr;
            }
            poll_state.reset(sock->startRecvUntilBytes(xsink, "\r\n\r\n", 4));
            if (!*xsink && poll_state) {
                qore_socket_private::limitHttpRead(xsink, poll_state.get(), sock->getMaxHeaderSize(), 0, "header");
            }
            if (*xsink || !poll_state) {
                poll_state.reset();
                done = true;
                return nullptr;
            }
        }

        int rc = poll_state->continuePoll(xsink);
        if (*xsink) {
            poll_state.reset();
            done = true;
            return nullptr;
        }
        if (rc) {
            return getSocketPollInfoHash(xsink, rc);
        }

        SimpleRefHolder<BinaryNode> bin(poll_state->takeOutput().get<BinaryNode>());
        poll_state.reset();

        size_t raw_size = bin->size();
        bytes_consumed = raw_size > 0;

        out = new QoreHashNode(autoTypeInfo);
        out->setKeyValue("size", static_cast<int64>(raw_size), xsink);
        if (*xsink) {
            done = true;
            return nullptr;
        }
        if (!raw_size) {
            out->setKeyValue("closed", true, xsink);
            done = true;
            return nullptr;
        }

        char* buf = reinterpret_cast<char*>(bin->giveBuffer());
        char* nbuf = reinterpret_cast<char*>(qore_socket_header_text_realloc(buf, raw_size + 1, "read-header"));
        if (!nbuf) {
            // the buffer has been freed
            qore_socket_raise_recv_string_memory_error(xsink, raw_size);
            done = true;
            return nullptr;
        }
        nbuf[raw_size] = '\0';
        QoreStringNodeHolder hdrstr(new QoreStringNode(nbuf, raw_size, raw_size + 1, sock->getEncoding()));

        ReferenceHolder<QoreHashNode> info(new QoreHashNode(autoTypeInfo), xsink);
        ReferenceHolder<QoreHashNode> hdr(
            qore_socket_private::get(*sock)->processHttpHeaderString(xsink, hdrstr, *info, source), xsink);
        if (*xsink) {
            done = true;
            return nullptr;
        }

        out->setKeyValue("hdr", hdr.release(), xsink);
        out->setKeyValue("info", info.release(), xsink);
        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return out.release();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "received" : "receiving";
    }

private:
    QoreSocket* sock;
    std::unique_ptr<AbstractPollState> poll_state;
    mutable ReferenceHolder<QoreHashNode> out;
    int source;
    bool bytes_consumed = false;
    bool done = false;
};

static QoreHashNode* qore_socket_exec_read_http_header(QoreSocket* s, QoreHashNode* info, int timeout_ms,
        qore_offset_t* rc, int source, ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_RECV);
    if (!io_guard) {
        if (rc) {
            *rc = -1;
        }
        return nullptr;
    }

    ValueHolder result(qore_socket_exec_poll(s,
        new QoreSocketControllerReadHttpHeaderPollOperation(s, source),
        timeout_ms, "readHTTPHeader", "received", xsink), xsink);
    if (*xsink) {
        if (rc) {
            *rc = -1;
        }
        return nullptr;
    }
    if (result->getType() != NT_HASH) {
        xsink->raiseException("SOCKET-HTTP-ERROR",
            "expected hash output from async HTTP header operation, got '%s'", result->getFullTypeName());
        if (rc) {
            *rc = -1;
        }
        return nullptr;
    }

    QoreHashNode* output = result->get<QoreHashNode>();
    QoreValue size_val = output->getKeyValue("size");
    if (size_val.getType() != NT_INT) {
        xsink->raiseException("SOCKET-HTTP-ERROR", "missing raw HTTP header size from async header operation");
        if (rc) {
            *rc = -1;
        }
        return nullptr;
    }
    if (rc) {
        *rc = static_cast<qore_offset_t>(size_val.getAsBigInt());
    }

    if (output->getKeyValue("closed").getAsBool()) {
        xsink->raiseException("SOCKET-HTTP-ERROR", "remote closed the connection while reading the HTTP header");
        return nullptr;
    }

    QoreValue hdr_val = output->getKeyValue("hdr");
    if (hdr_val.getType() != NT_HASH) {
        xsink->raiseException("SOCKET-HTTP-ERROR",
            "expected 'hdr' hash output from async HTTP header operation, got '%s'", hdr_val.getFullTypeName());
        if (rc) {
            *rc = -1;
        }
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> hdr(hdr_val.get<const QoreHashNode>()->hashRefSelf(), xsink);
    if (info) {
        QoreValue info_val = output->getKeyValue("info");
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

static QoreStringNode* qore_socket_exec_read_http_header_string(QoreSocket* s, int timeout_ms, int source,
        ExceptionSink* xsink) {
    // the rest of a chunked body that was not read to its end would be taken for the header (issue 7417)
    if (qore_socket_private::get(*s)->checkHttpChunkedBodyFinished(xsink)) {
        return nullptr;
    }
    SimpleRefHolder<QoreStringNode> raw(qore_socket_exec_recv_until_string(s, "\r\n\r\n", 4, timeout_ms,
        "readHTTPHeaderString", xsink, "header"));
    if (*xsink) {
        return nullptr;
    }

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

    qore_socket_private::get(*s)->do_data_event(QORE_EVENT_HTTP_HEADERS_READ, source, **hdr);
    return hdr.release();
}

static size_t qore_socket_exec_http_line_payload_size(const QoreStringNode& line) {
    // the line is taken as every reader of a chunked body takes it (issue 7417)
    return qore_socket_private::httpLinePayloadSize(line.c_str(), line.size());
}

static bool qore_socket_exec_http_blank_line(const QoreStringNode& line) {
    return !qore_socket_exec_http_line_payload_size(line);
}

static int qore_socket_exec_parse_http_chunk_size(const char* line_str, size_t line_len, int64_t& chunk_size,
        ExceptionSink* xsink) {
    return qore_socket_private::parseHttpChunkSize(line_str, line_len, chunk_size, xsink);
}

class QoreSocketControllerReadHttpChunkedBodyPollOperation : public SocketPollOperationBase {
public:
    enum class State {
        RecvChunkSize,
        RecvChunkData,
        RecvTrailer,
        Done,
    };

    DLLLOCAL QoreSocketControllerReadHttpChunkedBodyPollOperation(QoreSocket* sock, bool binary_body,
            bool read_once, int source)
            : sock(sock), out(nullptr), body_bin(binary_body ? new BinaryNode : nullptr),
            body_str(binary_body ? nullptr : new QoreStringNode(sock->getEncoding())),
            trailers(sock->getEncoding()), binary_body(binary_body), read_once(read_once), source(source) {
        assert(!read_once || binary_body);
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        bool close_socket = abortNeedsClose();
        poll_state.reset();
        if (close_socket) {
            qore_socket_close_from_controller(sock);
        }
        out = nullptr;
        data.discard();
        state = State::Done;
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        qore_socket_private* priv = qore_socket_private::get(*sock);
        if (!http_expect_cleared) {
            // the body is unfinished until the read reaches its end (issue 7417)
            priv->startHttpChunkedBodyRead();
            http_expect_cleared = true;
        }

        unsigned cancel_check = 0;
        while (!done) {
            if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "socket chunked body read")) {
                state = State::Done;
                return nullptr;
            }

            if (!poll_state) {
                startPoll(xsink);
                if (*xsink || !poll_state) {
                    state = State::Done;
                    done = true;
                    return nullptr;
                }
            }

            int rc = poll_state->continuePoll(xsink);
            if (*xsink) {
                poll_state.reset();
                state = State::Done;
                return nullptr;
            }
            if (rc) {
                return getSocketPollInfoHash(xsink, rc);
            }

            if (takePollOutput(xsink)) {
                state = State::Done;
                return nullptr;
            }

            int handle_rc = 0;
            switch (state) {
                case State::RecvChunkSize:
                    handle_rc = handleChunkSize(xsink, *priv);
                    break;
                case State::RecvChunkData:
                    handle_rc = handleChunkData(xsink, *priv);
                    break;
                case State::RecvTrailer:
                    handle_rc = handleTrailer(xsink, *priv);
                    break;
                case State::Done:
                    done = true;
                    return nullptr;
            }
            if (handle_rc || *xsink) {
                state = State::Done;
                return nullptr;
            }
        }

        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return out.release();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (state) {
            case State::RecvChunkSize:
                return "recv-chunk-size";
            case State::RecvChunkData:
                return "recv-chunk-data";
            case State::RecvTrailer:
                return "recv-chunk-trailer";
            case State::Done:
                return "received";
            default:
                return "unknown";
        }
    }

private:
    DLLLOCAL void startPoll(ExceptionSink* xsink) {
        switch (state) {
            case State::RecvChunkSize:
            case State::RecvTrailer:
                current_read_to_string = true;
                poll_state.reset(sock->startRecvUntilBytes(xsink, "\r\n", 2));
                if (!*xsink && poll_state) {
                    // the lines of the trailer section count together against the limit (qore#6867)
                    if (qore_socket_private::limitHttpRead(xsink, poll_state.get(), sock->getMaxHeaderSize(),
                            state == State::RecvTrailer ? trailers.size() : 0,
                            state == State::RecvTrailer ? "chunked body trailer" : "chunk size line")) {
                        poll_state.reset();
                    }
                }
                break;
            case State::RecvChunkData:
                current_read_to_string = false;
                poll_state.reset(sock->startRecv(xsink, static_cast<size_t>(current_chunk_size + 2)));
                break;
            case State::Done:
                break;
        }
    }

    DLLLOCAL int takePollOutput(ExceptionSink* xsink) {
        SimpleRefHolder<BinaryNode> bin(poll_state->takeOutput().get<BinaryNode>());
        poll_state.reset();
        if (current_read_to_string) {
            size_t len = bin->size();
            char* buf = reinterpret_cast<char*>(bin->giveBuffer());
            char* nbuf = reinterpret_cast<char*>(q_realloc(buf, len + 1));
            if (!nbuf) {
                xsink->outOfMemory();
                return -1;
            }
            nbuf[len] = '\0';
            data = new QoreStringNode(nbuf, len, len + 1, sock->getEncoding());
        } else {
            data = bin.release();
        }
        return 0;
    }

    DLLLOCAL int setOutputBody(ExceptionSink* xsink) {
        out = new QoreHashNode(autoTypeInfo);
        if (binary_body) {
            out->setKeyValue("body", body_bin.release(), xsink);
        } else {
            out->setKeyValue("body", body_str.release(), xsink);
        }
        return *xsink ? -1 : 0;
    }

    DLLLOCAL int handleChunkSize(ExceptionSink* xsink, qore_socket_private& priv) {
        ValueHolder line_val(data ? data->refSelf() : QoreValue(), xsink);
        data.discard();
        if (*xsink) {
            return -1;
        }
        if (line_val->getType() != NT_STRING) {
            xsink->raiseException("READ-HTTP-CHUNK-ERROR",
                "expected string output from async chunk-size read operation, got '%s'",
                line_val->getFullTypeName());
            return -1;
        }

        // note: the value can be held in inline short string storage, which has no QoreStringNode;
        // the node value helper materializes such values
        QoreStringNodeValueHelper line(*line_val);
        size_t line_len = qore_socket_exec_http_line_payload_size(**line);
        const char* line_str = line->c_str();
        int64_t chunk_size = 0;
        if (qore_socket_exec_parse_http_chunk_size(line_str, line_len, chunk_size, xsink)) {
            return -1;
        }

        priv.do_chunked_read(QORE_EVENT_HTTP_CHUNK_SIZE, static_cast<size_t>(chunk_size), line_len, source);
        bytes_consumed = true;

        if (!chunk_size) {
            if (setOutputBody(xsink)) {
                return -1;
            }
            state = State::RecvTrailer;
            return 0;
        }

        // the limit is applied before the chunk is read, so that no memory is allocated for data over it (issue
        // 7417)
        int64 body_size = binary_body ? static_cast<int64>(body_bin->size()) : static_cast<int64>(body_str->size());
        int64 max_chunked_body_size = priv.max_chunked_body_size.load(std::memory_order_relaxed);
        if (max_chunked_body_size > 0 && chunk_size > max_chunked_body_size - body_size) {
            xsink->raiseException("HTTP-BODY-TOO-LARGE", "chunked body size " QLLD " exceeds maximum " QLLD,
                body_size + static_cast<int64>(chunk_size), max_chunked_body_size);
            return -1;
        }

        current_chunk_size = chunk_size;
        state = State::RecvChunkData;
        return 0;
    }

    DLLLOCAL int handleChunkData(ExceptionSink* xsink, qore_socket_private& priv) {
        ValueHolder data_val(data ? data->refSelf() : QoreValue(), xsink);
        data.discard();
        if (*xsink) {
            return -1;
        }
        if (data_val->getType() != NT_BINARY) {
            xsink->raiseException("READ-HTTP-CHUNK-ERROR",
                "expected binary output from async chunk data read operation, got '%s'",
                data_val->getFullTypeName());
            return -1;
        }

        const BinaryNode* bin = data_val->get<const BinaryNode>();
        size_t chunk_size = static_cast<size_t>(current_chunk_size);
        if (bin->size() < chunk_size + 2) {
            xsink->raiseException("READ-HTTP-CHUNK-ERROR", "read " QLLD " bytes for HTTP chunk size " QLLD,
                (int64)(bin->size()), (int64)chunk_size);
            return -1;
        }
        // the chunk data ends with a line end (RFC 9112 section 7.1)
        if (memcmp(static_cast<const char*>(bin->getPtr()) + chunk_size, "\r\n", 2)) {
            xsink->raiseException("READ-HTTP-CHUNK-ERROR", "the data of a chunk of " QLLD " bytes is not followed by "
                "a line end", (int64)chunk_size);
            return -1;
        }

        priv.do_data_event(QORE_EVENT_HTTP_CHUNKED_DATA_READ, source, bin->getPtr(), chunk_size);
        bytes_consumed = true;
        if (qore_socket_append_http_body(xsink, binary_body ? *body_bin : nullptr,
                binary_body ? nullptr : *body_str, bin->getPtr(), chunk_size)) {
            return -1;
        }

        int64 body_size = binary_body ? static_cast<int64>(body_bin->size()) : static_cast<int64>(body_str->size());
        int64 max_chunked_body_size = priv.max_chunked_body_size.load(std::memory_order_relaxed);
        if (max_chunked_body_size > 0 && body_size > max_chunked_body_size) {
            xsink->raiseException("HTTP-BODY-TOO-LARGE", "chunked body size " QLLD " exceeds maximum " QLLD,
                body_size, max_chunked_body_size);
            return -1;
        }

        priv.do_chunked_read(QORE_EVENT_HTTP_CHUNKED_DATA_RECEIVED, chunk_size, chunk_size + 2, source);
        if (read_once) {
            if (setOutputBody(xsink)) {
                return -1;
            }
            state = State::Done;
            done = true;
            return 0;
        }

        current_chunk_size = 0;
        state = State::RecvChunkSize;
        return 0;
    }

    DLLLOCAL int handleTrailer(ExceptionSink* xsink, qore_socket_private& priv) {
        ValueHolder line_val(data ? data->refSelf() : QoreValue(), xsink);
        data.discard();
        if (*xsink) {
            return -1;
        }
        if (line_val->getType() != NT_STRING) {
            xsink->raiseException("READ-HTTP-CHUNK-ERROR",
                "expected string output from async chunk trailer read operation, got '%s'",
                line_val->getFullTypeName());
            return -1;
        }

        // note: the value can be held in inline short string storage, which has no QoreStringNode;
        // the node value helper materializes such values
        QoreStringNodeValueHelper line(*line_val);
        bytes_consumed = true;
        if (qore_socket_exec_http_blank_line(**line)) {
            if (!trailers.empty()) {
                // the trailer text is parsed as a C string, which a NUL character would cut off
                if (qore_socket_private::checkHttpHeaderNul(xsink, trailers.c_str(), trailers.size(),
                        "READ-HTTP-CHUNK-ERROR", "chunked body trailer")) {
                    return -1;
                }
                // the trailer fields are field lines, checked as RFC 9112 requires; an obsolete line folding is
                // replaced with spaces; the lines of a trailer section are read up to CRLF, so a bare LF line end or
                // an empty line in it is refused: the text after it would be lost
                if (qore_socket_private::checkHttpFieldLines(xsink, const_cast<char*>(trailers.c_str()), false,
                        false, "READ-HTTP-CHUNK-ERROR", "chunked body trailer", true, true)) {
                    return -1;
                }
                // the trailer fields are given under "trailers", and at the top level as the socket's field
                // placement allows, never with a name that is a key of the result (qore#6761)
                QoreHashNode* fields = new QoreHashNode(autoTypeInfo);
                out->setKeyValue("trailers", fields, nullptr);
                priv.convertHeaderToHash(*out, const_cast<char*>(trailers.c_str()), 0, nullptr, nullptr,
                    "response-headers-raw", fields, priv.http_fields_at_top_level.load(std::memory_order_relaxed));
                if (*xsink) {
                    return -1;
                }
                priv.do_read_http_header(QORE_EVENT_HTTP_FOOTERS_RECEIVED, *out, source);
            }
            // the whole body has been read
            priv.finishHttpChunkedBodyRead();
            state = State::Done;
            done = true;
            return 0;
        }

        trailers.concat(line->c_str(), line->size());
        return 0;
    }

    DLLLOCAL bool abortNeedsClose() const {
        if (bytes_consumed) {
            return true;
        }
        if (!poll_state) {
            return false;
        }
        if (current_read_to_string) {
            assert(dynamic_cast<SocketRecvUntilBytesPollState*>(poll_state.get()));
            return reinterpret_cast<SocketRecvUntilBytesPollState*>(poll_state.get())->mustCloseOnAbort();
        }
        assert(dynamic_cast<SocketRecvPollState*>(poll_state.get()));
        return reinterpret_cast<SocketRecvPollState*>(poll_state.get())->mustCloseOnAbort();
    }

    QoreSocket* sock;
    std::unique_ptr<AbstractPollState> poll_state;
    mutable ReferenceHolder<QoreHashNode> out;
    SimpleRefHolder<BinaryNode> body_bin;
    SimpleRefHolder<QoreStringNode> body_str;
    SimpleRefHolder<SimpleValueQoreNode> data;
    QoreString trailers;
    State state = State::RecvChunkSize;
    int64_t current_chunk_size = 0;
    bool binary_body = true;
    bool read_once = false;
    bool current_read_to_string = true;
    bool http_expect_cleared = false;
    int source = QORE_SOURCE_SOCKET;
    bool bytes_consumed = false;
    bool done = false;
};

static QoreHashNode* qore_socket_exec_read_http_chunked_body(QoreSocket* s, int timeout_ms,
        bool binary_body, bool read_once, const char* owner_name, int source, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", owner_name, xsink);
    if (*xsink) {
        return nullptr;
    }

    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_RECV);
    if (!io_guard) {
        return nullptr;
    }

    ValueHolder rv(qore_socket_exec_poll(s,
        new QoreSocketControllerReadHttpChunkedBodyPollOperation(s, binary_body, read_once, source),
        timeout_ms, owner_name, "received", xsink), xsink);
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

static bool qore_socket_exec_process_sse_char_intern(qore_socket_private* priv, QoreString& str, int& eol_count,
        char c) {
    if (priv->sse_got_cr) {
        priv->sse_got_cr = false;
        if (c == '\n') {
            return false;
        }
    }

    if (c == '\r') {
        str.concat('\n');
        priv->sse_got_cr = true;
        return ++eol_count == 2;
    }

    if (c == '\n') {
        str.concat('\n');
        return ++eol_count == 2;
    }

    if (eol_count) {
        eol_count = 0;
    }
    str.concat(c);
    return false;
}

//! Adds a byte of a server-sent event stream read from the socket to the event read so far
/** One leading byte order mark of the stream is ignored, as the event stream format requires

    @return true if the event is complete
*/
static bool qore_socket_exec_process_sse_char(qore_socket_private* priv, QoreString& str, int& eol_count, char c) {
    return priv->sse_bom.add(c, [priv, &str, &eol_count](char b) {
        return qore_socket_exec_process_sse_char_intern(priv, str, eol_count, b);
    });
}

//! Reads a server-sent event
/** @param s the socket
    @param alg the decompression algorithm of the stream, or nullptr if it is not compressed
    @param max_event_size the maximum size of an event in bytes; <= 0 means no limit
    @param timeout_ms the timeout
    @param xsink exception sink
*/
static QoreHashNode* qore_socket_exec_read_server_sent_event(QoreSocket* s, const char* alg, int64 max_event_size,
        int timeout_ms, ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_RECV);
    if (!io_guard) {
        return nullptr;
    }

    std::unique_ptr<QoreSocketControllerReadServerSentEventPollOperation> op(
        new QoreSocketControllerReadServerSentEventPollOperation(s, alg, max_event_size, xsink));
    if (*xsink) {
        return nullptr;
    }
    ValueHolder rv(qore_socket_exec_poll(s, op.release(), timeout_ms, "readServerSentEvent", "received", xsink),
        xsink);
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

static int64 qore_socket_exec_recv_integer(QoreSocket* s, const char* meth, int len, void* targ, int timeout_ms,
        ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> bin(qore_socket_exec_recv_binary(s, len, timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    if (bin->size() != static_cast<size_t>(len)) {
        xsink->raiseException("SOCKET-RECV-ERROR",
            "expected %d byte(s) from Socket::%s(), got " QLLD,
            len, meth, static_cast<int64>(bin->size()));
        return -1;
    }
    memcpy(targ, bin->getPtr(), len);
    return len;
}

void se_ssl_already_established(const char* cname, const char* mname, ExceptionSink* xsink) {
    assert(xsink);
    xsink->raiseException("SOCKET-SSL-STATE-ERROR", "error in %s::%s(): SSL already established", cname, mname);
}

#ifdef _Q_WINDOWS
int sock_get_raw_error() {
    return WSAGetLastError();
}

void sock_set_raw_error(int rc) {
    qore_socket_set_raw_error(rc);
}

static int qore_windows_set_errno(int rc) {
    switch (rc) {
        case 0:
            errno = 0;
            break;

        case WSANOTINITIALISED:
        case WSAEINVAL:
        case WSAENOTSOCK:
        case WSAEADDRNOTAVAIL:
        case WSAEAFNOSUPPORT:
        case WSAEOPNOTSUPP:
            errno = EINVAL;
            break;

        case WSAEADDRINUSE:
            errno = EIO;
            break;

        case WSAENETDOWN:
            errno = ENODEV;
            break;

        case WSAEFAULT:
            errno = EFAULT;
            break;

        case WSAENOBUFS:
            errno = ENOMEM;
            break;

        case WSAETIMEDOUT:
            errno = ETIMEDOUT;
            break;

        case WSAECONNREFUSED:
            errno = ECONNREFUSED;
            break;

        case WSAENOTCONN:
            errno = ENOTCONN;
            break;

        case WSAEBADF:
            errno = EBADF;
            break;

        case WSAECONNRESET:
        case WSAECONNABORTED:
            errno = ECONNRESET;
            break;

        case WSAEWOULDBLOCK:
        case WSAEALREADY:
        case WSAEINPROGRESS:
            errno = EAGAIN;
            break;

        case WSAEINTR:
            errno = EINTR;
            break;

        default:
            printd(0, "sock_get_error() unknown code %d; about to assert()\n", rc);
            assert(false);
            errno = EFAULT;
            break;
    }

    return errno;
}

int windows_set_errno() {
    return qore_windows_set_errno(WSAGetLastError());
}

int sock_get_error() {
    return windows_set_errno();
}

int check_windows_rc(int rc) {
    if (rc != SOCKET_ERROR) {
        return 0;
    }

    windows_set_errno();
    return -1;
}

void qore_socket_error_intern(int rc, ExceptionSink* xsink, const char* err, const char* cdesc, const char* mname,
        const char* host, const char* svc, const struct sockaddr *addr) {
    qore_windows_set_errno(rc);
    assert(xsink);

    QoreStringNode* desc = new QoreStringNode;
    if (mname)
        desc->sprintf("error while executing Socket::%s(): ", mname);

    desc->concat(cdesc);

    if (addr) {
        assert(!host);
        assert(!svc);

        concat_target(*desc, addr);
    } else {
        if (host && host[0]) {
            desc->sprintf(" (target: %s", host);
            if (svc && strcmp(svc, "-1")) {
                desc->sprintf(":%s", svc);
            }
            desc->concat(")");
        }
    }

    if (!errno) {
        xsink->raiseException(err, desc);
        return;
    }

    desc->concat(": ");
    char* buf;
    // get windows error message
    if (!FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER, 0, rc, LANG_USER_DEFAULT, (LPTSTR)&buf, 0, 0)) {
        assert(!buf);
        desc->sprintf("Windows FormatMessage() failed on error code %d", rc);
    } else
        assert(buf);

    desc->concat(buf);
    free(buf);

    xsink->raiseException(err, desc);
}

void qore_socket_error(ExceptionSink* xsink, const char* err, const char* cdesc, const char* mname, const char* host,
        const char* svc, const struct sockaddr *addr) {
    qore_socket_error_intern(WSAGetLastError(), xsink, err, cdesc, mname, host, svc, addr);
}
#else
int sock_get_raw_error() {
    return errno;
}

int sock_get_error() {
    return errno;
}

void sock_set_raw_error(int rc) {
    errno = rc;
}

void qore_socket_error_intern(int rc, ExceptionSink* xsink, const char* err, const char* cdesc, const char* mname,
        const char* host, const char* svc, const struct sockaddr *addr) {
    assert(rc);
    assert(xsink);

    QoreStringNode* desc = new QoreStringNode;
    if (mname) {
        desc->sprintf("error while executing Socket::%s(): ", mname);
    }

    desc->concat(cdesc);

    if (addr) {
        assert(!host);
        assert(!svc);

        concat_target(*desc, addr);
    } else {
        if (host) {
            desc->sprintf(" (target: %s", host);
            if (svc && strcmp(svc, "-1")) {
                desc->sprintf(":%s", svc);
            }
            desc->concat(")");
        }
    }

    xsink->raiseErrnoException(err, rc, desc);
}

void qore_socket_error(ExceptionSink* xsink, const char* err, const char* cdesc, const char* mname, const char* host,
        const char* svc, const struct sockaddr *addr) {
    qore_socket_error_intern(errno, xsink, err, cdesc, mname, host, svc, addr);
}
#endif

int do_read_error(qore_offset_t rc, const char* method_name, int timeout_ms, ExceptionSink* xsink) {
    if (rc > 0) {
        return 0;
    }
    if (!*xsink) {
        qore_socket_ops::doException(rc, method_name, timeout_ms, xsink);
    }
    return -1;
}

void concat_target(QoreString& str, const struct sockaddr *addr, const char* type) {
    QoreString host;
    q_addr_to_string2(addr, host);
    if (!host.empty()) {
        int port = q_get_port_from_addr(addr);
        str.sprintf(" (%s: %s", type, host.c_str());
        if (port != -1) {
            str.sprintf(":%d", port);
        }
        str.concat(')');
    }
}

qore_socket_op_helper::qore_socket_op_helper(qore_socket_private* sock) : s(sock) {
    assert(s->in_op == -1);
    s->in_op = q_gettid();;
}

qore_socket_op_helper::~qore_socket_op_helper() {
    s->in_op = -1;
}

qore_socket_private::SslRef qore_socket_private::getSsl() {
    CloseLockHelper cl(*this);
    SSLSocketHelper* s = ssl.load(std::memory_order_relaxed);
    if (s) {
        s->ref();
    }
    return SslRef(s);
}

qore_socket_private::IoUseHelper::IoUseHelper(qore_socket_private& priv) : priv(priv) {
    CloseLockHelper cl(priv);
    if (priv.sock != QORE_INVALID_SOCKET) {
        if (!priv.shared_fd || priv.shared_fd->fd != priv.sock) {
            priv.shared_fd = std::make_shared<SharedDescriptor>(priv.sock);
        }
        fd = priv.shared_fd;
    }
    if (SSLSocketHelper* s = priv.ssl.load(std::memory_order_relaxed)) {
        s->ref();
        ssl.assign(s);
    }
}

std::shared_ptr<qore_socket_private::DescriptorHold> qore_socket_private::DescriptorHold::take(
        qore_socket_private& priv, int fd) {
    CloseLockHelper cl(priv);
    if (priv.sock == QORE_INVALID_SOCKET || priv.sock != fd) {
        return nullptr;
    }
    if (!priv.shared_fd || priv.shared_fd->fd != priv.sock) {
        priv.shared_fd = std::make_shared<SharedDescriptor>(priv.sock);
    }
    // made with its own deleter, which identifies it (see qore_descriptor_hold_set_close_wake())
    return std::shared_ptr<DescriptorHold>(new DescriptorHold(priv, priv.shared_fd), Deleter());
}

std::shared_ptr<void> qore_socket_private::holdGenerationWake(std::function<void()> wake) {
    struct Registration {
        qore_socket_private& sock;
        std::shared_ptr<std::function<void()>> wake;

        Registration(qore_socket_private& sock, std::function<void()> fn)
                : sock(sock), wake(std::make_shared<std::function<void()>>(std::move(fn))) {
            sock.ref();
        }
        ~Registration() {
            {
                CloseLockHelper cl(sock);
                auto& wakes = sock.generation_wakes;
                wakes.erase(std::remove(wakes.begin(), wakes.end(), wake), wakes.end());
            }
            sock.deref();
        }
    };

    auto hold = std::make_shared<Registration>(*this, std::move(wake));
    CloseLockHelper cl(*this);
    if (sock != QORE_INVALID_SOCKET) {
        return nullptr;
    }
#ifdef DEBUG
    dbgCheckWakeAllocation(WakeAllocation::SocketList);
#endif
    generation_wakes.push_back(hold->wake);
    return hold;
}

void qore_socket_private::DescriptorHold::setCloseWake(std::function<void()> wake) {
    bool given_up;
    {
        CloseLockHelper cl(*priv);
        if (close_wake) {
            auto& v = fd->close_wakes;
            v.erase(std::remove(v.begin(), v.end(), close_wake), v.end());
        }
        close_wake = std::make_shared<std::function<void()>>(std::move(wake));
        fd->close_wakes.push_back(close_wake);
        // the socket gave the descriptor up since the hold was taken: the close ran no wake of this hold
        given_up = fd->close_on_release;
    }
    if (given_up) {
        (*close_wake)();
    }
}

bool qore_descriptor_hold_set_close_wake(const std::shared_ptr<void>& hold, std::function<void()> wake) {
    if (!hold || !std::get_deleter<qore_socket_private::DescriptorHold::Deleter>(hold)) {
        return false;
    }
    try {
        static_cast<qore_socket_private::DescriptorHold*>(hold.get())->setCloseWake(std::move(wake));
    } catch (...) {
        // no memory: the registration has no wake
        return false;
    }
    return true;
}

qore_socket_private::DescriptorHold::DescriptorHold(qore_socket_private& priv, std::shared_ptr<SharedDescriptor> fd)
        : priv(&priv), fd(std::move(fd)) {
    priv.ref();
}

qore_socket_private::DescriptorHold::~DescriptorHold() {
    {
        // the last use of a descriptor that the socket gave up closes it; every release of a descriptor is made with
        // close_m held
        CloseLockHelper cl(*priv);
        if (close_wake) {
            auto& v = fd->close_wakes;
            v.erase(std::remove(v.begin(), v.end(), close_wake), v.end());
        }
        fd.reset();
    }
    priv->deref();
}

qore_socket_private::IoUseHelper::~IoUseHelper() {
    if (fd) {
        // the last use of a descriptor that the socket gave up closes it; every release of a descriptor is made with
        // close_m held
        CloseLockHelper cl(priv);
        fd.reset();
    }
}

SSLSocketHelperHelper::SSLSocketHelperHelper(qore_socket_private* sock, bool set_thread_context) : s(sock),
        ssl(new SSLSocketHelper(*sock)) {
    // the second reference is this object's own, released by the destructor: a thread closing the socket while the
    // connection is set up releases the socket's reference
    ssl->ref();
    {
        qore_socket_private::CloseLockHelper cl(*s);
        assert(!s->ssl.load(std::memory_order_relaxed));
        s->ssl.store(ssl, std::memory_order_relaxed);
    }
    s->advanceTlsStateGen();

    //printd(5, "SSLSocketHelperHelper::SSLSocketHelperHelper() priv: %p STC: %d CR: %d\n", s, set_thread_context, s->ssl_capture_remote_cert);

    if (set_thread_context && !qore_socket_private::current_socket && s->ssl_capture_remote_cert) {
        qore_socket_private::current_socket = s;
        context_saved = true;
    }
}

SSLSocketHelperHelper::~SSLSocketHelperHelper() {
    if (context_saved) {
        qore_socket_private::current_socket = nullptr;
        //printd(5, "SSLSocketHelperHelper::~SSLSocketHelperHelper() priv: %p RESET\n", s);
    }
    ssl->deref();
}

void qore_socket_private::clearSsl(SSLSocketHelper* expected_ssl) {
    if (!expected_ssl) {
        return;
    }
    bool release;
    {
        CloseLockHelper cl(*this);
        release = ssl.load(std::memory_order_relaxed) == expected_ssl;
        if (release) {
            ssl.store(nullptr, std::memory_order_relaxed);
        }
    }
    if (release) {
        advanceTlsStateGen();
        expected_ssl->deref();
    }
}

void qore_socket_private::closeIfMatchingSsl(SSLSocketHelper* expected_ssl) {
    if (!expected_ssl) {
        return;
    }
    QoreStringNode* old_ssl_err_str = nullptr;
    QoreObject* old_remote_cert = nullptr;
    std::shared_ptr<Http2Session> old_h2_session;
    CloseWakes wakes;
    std::function<void(int32_t, Http2StreamInfo*, ExceptionSink*)> old_h2_stream_complete_callback;
    bool matched = false;
    {
        CloseLockHelper cl(*this);
        if (ssl.load(std::memory_order_relaxed) != expected_ssl) {
            return;
        }
        matched = true;
        old_ssl_err_str = ssl_err_str;
        ssl_err_str = nullptr;
        old_remote_cert = remote_cert;
        remote_cert = nullptr;
        old_h2_session = h2_session.take();
        wakes.swap(generation_wakes);
        old_h2_stream_complete_callback.swap(h2_stream_complete_callback);

        ssl.store(nullptr, std::memory_order_relaxed);
        if (sock >= 0) {
            ::shutdown(sock, SHUTDOWN_ARG);
            if (!socketname.empty()) {
                if (del) {
                    if (socket_dirfd >= 0) {
                        unlinkat(socket_dirfd, socket_leaf.c_str(), 0);
                    } else {
                        unlink(socketname.c_str());
                    }
                }
                socketname.clear();
            }
            if (socket_dirfd >= 0) {
                ::close(socket_dirfd);
                socket_dirfd = -1;
                socket_leaf.clear();
            }
            try {
                do_close_event();
            } catch (const std::bad_alloc&) {
                // Best-effort event during rollback/destructor cleanup
            }
            ++connection_id;
            close_and_reset_locked();
        } else {
            ++fd_generation;
            if (socket_dirfd >= 0) {
                ::close(socket_dirfd);
                socket_dirfd = -1;
                socket_leaf.clear();
            }
        }
    }
    if (matched) {
        advanceTlsStateGen();
        expected_ssl->deref();
        old_h2_session.reset();
        old_h2_stream_complete_callback = nullptr;
        if (old_remote_cert) {
            old_remote_cert->deref(nullptr);
        }
        if (old_ssl_err_str) {
            old_ssl_err_str->deref();
        }
        runCloseWakes(wakes);
        runPendingCloseWakes();
    }
}

PendingSslHandshake::PendingSslHandshake(qore_socket_private* sock, bool close_on_clear)
        : sock(sock), close_on_clear(close_on_clear) {
    sock->ref();
}

PendingSslHandshake::~PendingSslHandshake() {
    clear();
    sock->deref();
}

void PendingSslHandshake::clear() {
    if (ssl) {
        SSLSocketHelper* s = ssl;
        ssl = nullptr;
        if (close_on_clear) {
            sock->closeIfMatchingSsl(s);
        } else {
            sock->clearSsl(s);
        }
        s->deref();
    }
}

void PendingSslHandshake::release() {
    if (ssl) {
        SSLSocketHelper* s = ssl;
        ssl = nullptr;
        s->deref();
    }
}

void SSLSocketHelperHelper::error() {
    // the socket's reference is already released if the socket was closed while the connection was set up, by
    // another thread or by handleErrorIntern()
    s->clearSsl(ssl);
}

SSLSocketHelper::~SSLSocketHelper() {
    if (staged) {
        stopStaging();
    }
    if (ssl) {
        SSL_free(ssl);
    }
    if (ctx) {
        SSL_CTX_free(ctx);
    }
    // the connection that carried this one is released after this connection's BIO, which refers to it
    if (outer) {
        outer->deref();
    }
}

int SSLSocketHelper::getClientVerifyMode(ExceptionSink* xsink, const char* mname) const {
    bool from_global;
    int mode = qs.getClientSslVerifyMode(from_global);
    assert(mode >= 0);
    // a connection that verifies the peer because of TlsVerifyMode::Strict must also verify the host name, which
    // needs the name of the host (qore#8721)
    if (from_global && qs.getClientVerifyHost().empty()) {
        if (!xsink) {
            return -1;
        }
        xsink->raiseException("SOCKET-SSL-ERROR", "error in Socket::%s(): the TLS client connection has no target "
            "host name, so the certificate of the peer cannot be verified for its host as the process-wide TLS "
            "verification mode TlsVerifyMode::Strict requires; set the verification of the connection explicitly "
            "(for example with Socket::setSslVerifyMode() or Socket::acceptAllCertificates()), or see "
            "set_global_tls_verify_mode()", mname);
        return -1;
    }
    return mode;
}

int SSLSocketHelper::setIntern(ExceptionSink* xsink, const char* mname, int sd, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey, int verify_mode, const std::string& verify_host) {
    SSLSocketReferenceHelper ssrh(this);
    QoreOpenSSLErrorClearer err_clearer;

    assert(!ssl);
    assert(!ctx);
    ctx = SSL_CTX_new(meth);
    if (!ctx) {
        sslError(xsink, mname, "SSL_CTX_new", true, SslCall::Setup);
        assert(*xsink);
        return -1;
    }
    if (cert) {
        if (!SSL_CTX_use_certificate(ctx, cert->getData())) {
            sslError(xsink, mname, "SSL_CTX_use_certificate", true, SslCall::Setup);
            assert(*xsink);
            return -1;
        }
        if (!cert->priv->chain.empty()) {
            for (auto& i : cert->priv->chain) {
                if (!SSL_CTX_add_extra_chain_cert(ctx, X509_dup(i))) {
                    sslError(xsink, mname, "SSL_CTX_add_extra_chain_cert", true, SslCall::Setup);
                    assert(*xsink);
                    return -1;
                }
            }
        }
    }
    if (pkey) {
        if (!SSL_CTX_use_PrivateKey(ctx, pkey->getData())) {
            sslError(xsink, mname, "SSL_CTX_use_PrivateKey", true, SslCall::Setup);
            assert(*xsink);
            return -1;
        }
    }

    ssl = SSL_new(ctx);
    if (!ssl) {
        sslError(xsink, mname, "SSL_new", true, SslCall::Setup);
        assert(*xsink);
        return -1;
    }

    SSL_set_ex_data(ssl, qore_ssl_data_index, &qs);
    // a handshake can change the cipher of the connection
    SSL_set_info_callback(ssl, infoCallback);

    // turn on SSL_MODE_ENABLE_PARTIAL_WRITE
    SSL_set_mode(ssl, SSL_MODE_ENABLE_PARTIAL_WRITE);

    // turn on SSL_MODE_AUTO_RETRY for blocking I/O
    SSL_set_mode(ssl, SSL_MODE_AUTO_RETRY);

    // Allow retrying SSL_write() with a moved buffer address (same contents).
    // Without this, if SSL_write() returns SSL_ERROR_WANT_WRITE and the send
    // buffer is reallocated before the retry (e.g. std::vector realloc in
    // Http2Session::sendPendingData), OpenSSL raises SSL_R_BAD_WRITE_RETRY.
    SSL_set_mode(ssl, SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);

    // set the socket file descriptor; a connection layered over another TLS connection gets its BIO from
    // setLayeredClient()
    if (sd != QORE_INVALID_SOCKET) {
        SSL_set_fd(ssl, sd);
    }

    // treat EOF as a normal shutdown
    SSL_set_options(ssl, SSL_OP_IGNORE_UNEXPECTED_EOF);

    // set verification mode
    if (verify_mode != SSL_VERIFY_NONE) {
        if (applyVerifyMode(xsink, mname, verify_mode, qs.ssl_accept_all_certs, verify_host)) {
            return -1;
        }
    }

    if (qore_library_options & QLO_MINIMUM_TLS_13) {
        if (!SSL_set_min_proto_version(ssl, TLS1_3_VERSION)) {
            sslError(xsink, mname, "SSL_set_min_proto_version", true, SslCall::Setup);
            assert(*xsink);
            return -1;
        }
    } else if (qore_library_options & QLO_DISABLE_TLS_13) {
        if (!SSL_set_max_proto_version(ssl, TLS1_2_VERSION)) {
            sslError(xsink, mname, "SSL_set_max_proto_version", true, SslCall::Setup);
            assert(*xsink);
            return -1;
        }
    }

    return 0;
}

int SSLSocketHelper::setClient(ExceptionSink* xsink, const char* mname, const char* sni_target_host, int sd,
        QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey) {
    int verify_mode = getClientVerifyMode(xsink, mname);
    if (verify_mode < 0) {
        return -1;
    }
    meth = TLS_client_method();
    int rc = setIntern(xsink, mname, sd, cert, pkey, verify_mode, qs.getClientVerifyHost());
    // no server name is sent without one: OpenSSL refuses an empty name, which made every TLS connection without a
    // target host name (over a UNIX domain socket, for example) fail (qore#8721)
    if (!rc && sni_target_host && *sni_target_host) {
        // issue #3053 set TLS server name for servers that require SNI
        assert(ssl);
        SSLSocketReferenceHelper ssrh(this);
        ERR_clear_error();
        if (!SSL_set_tlsext_host_name(ssl, sni_target_host)) {
            sslError(xsink, mname, "SSL_set_tlsext_host_name", true, SslCall::Setup);
            assert(*xsink);
            return -1;
        }
    }
    return rc;
}

int SSLSocketHelper::setLayeredClient(ExceptionSink* xsink, const char* mname, const char* sni_target_host,
        SSLSocketHelper* outer_conn, QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey) {
    assert(!outer);
    assert(outer_conn && outer_conn->ssl);
    // the reference is released by the destructor in any case
    outer = outer_conn;
    int verify_mode = getClientVerifyMode(xsink, mname);
    if (verify_mode < 0) {
        return -1;
    }
    meth = TLS_client_method();
    if (setIntern(xsink, mname, QORE_INVALID_SOCKET, cert, pkey, verify_mode, qs.getClientVerifyHost())) {
        return -1;
    }
    SSLSocketReferenceHelper ssrh(this);
    ERR_clear_error();
    BIO_METHOD* bio_meth = getLayeredBioMethod();
    BIO* bio = bio_meth ? BIO_new(bio_meth) : nullptr;
    if (!bio) {
        sslError(xsink, mname, "BIO_new", true, SslCall::Setup);
        assert(*xsink);
        return -1;
    }
    BIO_set_data(bio, outer);
    // the SSL object takes over the reference to the BIO, used for both reading and writing
    SSL_set_bio(ssl, bio, bio);

    // no server name is sent without one; OpenSSL refuses an empty name (qore#8721)
    if (sni_target_host && *sni_target_host) {
        // issue #3053 set TLS server name for servers that require SNI
        if (!SSL_set_tlsext_host_name(ssl, sni_target_host)) {
            sslError(xsink, mname, "SSL_set_tlsext_host_name", true, SslCall::Setup);
            assert(*xsink);
            return -1;
        }
    }
    return 0;
}

void SSLSocketHelper::initLibrary() {
    getLayeredBioMethod();
}

BIO_METHOD* SSLSocketHelper::getLayeredBioMethod() {
    // created once and kept for the lifetime of the process
    static BIO_METHOD* bio_meth = []() -> BIO_METHOD* {
        BIO_METHOD* m = BIO_meth_new(BIO_get_new_index() | BIO_TYPE_SOURCE_SINK, "qore layered TLS");
        if (!m) {
            return nullptr;
        }
        if (!BIO_meth_set_write_ex(m, layeredBioWrite)
                || !BIO_meth_set_read_ex(m, layeredBioRead)
                || !BIO_meth_set_ctrl(m, layeredBioCtrl)
                || !BIO_meth_set_create(m, layeredBioCreate)) {
            BIO_meth_free(m);
            return nullptr;
        }
        return m;
    }();
    return bio_meth;
}

bool SSLSocketHelper::setLayeredBioRetry(BIO* bio, SSL* outer_ssl, int rc) {
    // the socket is readable or writable for the outer connection exactly when the layered connection can continue,
    // so the retry reason of the outer connection is the retry reason of the layered connection
    switch (SSL_get_error(outer_ssl, rc)) {
        case SSL_ERROR_WANT_READ:
            BIO_set_retry_read(bio);
            return true;
        case SSL_ERROR_WANT_WRITE:
            BIO_set_retry_write(bio);
            return true;
        default:
            return false;
    }
}

int SSLSocketHelper::layeredBioWrite(BIO* bio, const char* data, size_t len, size_t* written) {
    SSLSocketHelper* o = static_cast<SSLSocketHelper*>(BIO_get_data(bio));
    BIO_clear_retry_flags(bio);
    int rc = SSL_write_ex(o->ssl, data, len, written);
    if (rc > 0) {
        return 1;
    }
    *written = 0;
    setLayeredBioRetry(bio, o->ssl, rc);
    return 0;
}

int SSLSocketHelper::layeredBioRead(BIO* bio, char* data, size_t len, size_t* read) {
    SSLSocketHelper* o = static_cast<SSLSocketHelper*>(BIO_get_data(bio));
    BIO_clear_retry_flags(bio);
    int rc = SSL_read_ex(o->ssl, data, len, read);
    if (rc > 0) {
        return 1;
    }
    // without a retry flag, this is the end of the data: the outer connection was closed or failed
    *read = 0;
    setLayeredBioRetry(bio, o->ssl, rc);
    return 0;
}

long SSLSocketHelper::layeredBioCtrl(BIO* bio, int cmd, long /* num */, void* /* ptr */) {
    SSLSocketHelper* o = static_cast<SSLSocketHelper*>(BIO_get_data(bio));
    switch (cmd) {
        case BIO_CTRL_FLUSH:
            return 1;
        case BIO_CTRL_PENDING:
            // data already decrypted by the outer connection can be read without waiting for the socket
            return o ? SSL_pending(o->ssl) : 0;
        case BIO_C_GET_FD:
            // this BIO has no file descriptor of its own
            return -1;
        default:
            return 0;
    }
}

int SSLSocketHelper::layeredBioCreate(BIO* bio) {
    BIO_set_init(bio, 1);
    return 1;
}

int SSLSocketHelper::setServer(ExceptionSink* xsink, const char* mname, int sd, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey) {
    meth = TLS_server_method();
    // a server connection requests a certificate from the client only if the socket sets a mode; the process-wide
    // TLS verification mode applies to client connections only (qore#8721)
    return setIntern(xsink, mname, sd, cert, pkey, qs.ssl_verify_mode, qs.client_target);
}

int SSLSocketHelper::setAlpnProtocols(const std::vector<std::string>& protocols) {
    if (!ssl) {
        return -1;
    }

    // Build wire format: length-prefixed strings
    alpn_wire_format.clear();
    for (const auto& proto : protocols) {
        if (proto.empty() || proto.size() > 255) {
            continue;  // Skip invalid protocol names
        }
        alpn_wire_format.push_back(static_cast<unsigned char>(proto.size()));
        alpn_wire_format.insert(alpn_wire_format.end(), proto.begin(), proto.end());
    }

    if (alpn_wire_format.empty()) {
        return -1;
    }

    // Set ALPN protocols for client
    QoreOpenSSLErrorScope err_scope;
    if (SSL_set_alpn_protos(ssl, alpn_wire_format.data(), alpn_wire_format.size()) != 0) {
        return -1;
    }
    return 0;
}

void SSLSocketHelper::setServerAlpnProtocols(const std::vector<std::string>& protocols) {
    server_alpn_protocols = protocols;

    if (ctx && !protocols.empty()) {
        // Set the ALPN selection callback for server
        SSL_CTX_set_alpn_select_cb(ctx, alpnSelectCallback, this);
    }
}

void SSLSocketHelper::infoCallback(const SSL* ssl, int where, int ret) {
    if (!(where & (SSL_CB_HANDSHAKE_START | SSL_CB_HANDSHAKE_DONE))) {
        return;
    }
    qore_socket_private* qs = reinterpret_cast<qore_socket_private*>(SSL_get_ex_data(ssl, qore_ssl_data_index));
    if (qs) {
        qs->advanceTlsStateGen();
    }
}

int SSLSocketHelper::alpnSelectCallback(SSL* ssl, const unsigned char** out, unsigned char* outlen,
        const unsigned char* in, unsigned int inlen, void* arg) {
    SSLSocketHelper* helper = static_cast<SSLSocketHelper*>(arg);
    if (!helper || helper->server_alpn_protocols.empty()) {
        return SSL_TLSEXT_ERR_NOACK;
    }

    // Parse client protocols and select first match
    const unsigned char* p = in;
    const unsigned char* end = in + inlen;

    while (p < end) {
        unsigned char proto_len = *p++;
        if (p + proto_len > end) {
            break;
        }

        std::string client_proto(reinterpret_cast<const char*>(p), proto_len);
        for (const auto& supported : helper->server_alpn_protocols) {
            if (client_proto == supported) {
                *out = p;
                *outlen = proto_len;
                return SSL_TLSEXT_ERR_OK;
            }
        }
        p += proto_len;
    }

    return SSL_TLSEXT_ERR_NOACK;
}

std::string SSLSocketHelper::getAlpnProtocol() const {
    if (!ssl) {
        return "";
    }

    const unsigned char* proto = nullptr;
    unsigned int len = 0;
    SSL_get0_alpn_selected(ssl, &proto, &len);
    if (proto && len > 0) {
        return std::string(reinterpret_cast<const char*>(proto), len);
    }
    return "";
}

bool SSLSocketHelper::isHttp2() const {
    int rec = recordedHttp2();
    if (rec >= 0) {
        return rec;
    }
    return getAlpnProtocol() == "h2";
}

void SSLSocketHelper::recordAlpn() {
    h2_negotiated.store(getAlpnProtocol() == "h2" ? 1 : 0, std::memory_order_release);
}

int SSLSocketHelper::pending() const {
    int rc = ssl ? SSL_pending(ssl) : 0;
    // data decrypted by the outer connection of a layered connection is not in the socket anymore, so it must be
    // reported as pending, or a reader would wait for the socket to become readable
    if (!rc && outer) {
        rc = outer->pending();
    }
    return rc;
}

// returns 0 = success, 1 = need SOCK_POLLIN, 2 = need SOCK_POLLOUT, < 0 = error
int SSLSocketHelper::startConnect(ExceptionSink* xsink) {
    SSLSocketReferenceHelper ssrh(this, true);

    OptionalNonBlockingHelper nbh(qs, true, xsink);
    if (*xsink) {
        return QSE_SSL_ERR;
    }

    ERR_clear_error();
    int rc = SSL_connect(ssl);

    if (rc != 1) {
        int err = SSL_get_error(ssl, rc);
        //printd(5, "SSLSocketHelper::startConnect() rc: %d err: %d\n", rc, err);
        switch (err) {
            case SSL_ERROR_WANT_READ:
                return SOCK_POLLIN;
            case SSL_ERROR_WANT_WRITE:
                return SOCK_POLLOUT;
            case SSL_ERROR_SYSCALL: {
                return sysCallError(xsink, rc, "startConnect", "SSL_connect");
            }
            case SSL_ERROR_ZERO_RETURN:
                // remote closed the connection
                break;
            default:
                printd(5, "SSLSocketHelper::startConnect() SSL_get_error() reports error %d\n", err);
                break;
        }

        if (sslError(xsink, "startConnect", "SSL_connect", true)) {
            return QSE_SSL_ERR;
        }
    } else {
        // the handshake completed: the negotiated protocol does not change any more
        recordAlpn();
    }

    return 0;
}

// returns 0 for success, 1 = need SOCK_POLLIN, 2 = need SOCK_POLLOUT, < 0 = error
int SSLSocketHelper::startAccept(ExceptionSink* xsink) {
    SSLSocketReferenceHelper ssrh(this, true);

    OptionalNonBlockingHelper nbh(qs, true, xsink);
    if (*xsink) {
        return QSE_SSL_ERR;
    }

    ERR_clear_error();
    int rc = SSL_accept(ssl);

    if (rc != 1) {
        int err = SSL_get_error(ssl, rc);
        switch (err) {
            case SSL_ERROR_WANT_READ:
                return SOCK_POLLIN;
            case SSL_ERROR_WANT_WRITE:
                return SOCK_POLLOUT;
            case SSL_ERROR_SYSCALL: {
                return sysCallError(xsink, rc, "startAccept", "SSL_accept");
            }
            default:
                printd(3, "SSLSocketHelper::startAccept() err: %d\n", err);
                break;
        }
        if (sslError(xsink, "startAccept", "SSL_accept", true)) {
            return QSE_SSL_ERR;
        }
    } else {
        // the handshake completed: the negotiated protocol does not change any more
        recordAlpn();
    }

    return 0;
}

int SSLSocketHelper::startShutdown(ExceptionSink* xsink) {
    SSLSocketReferenceHelper ssrh(this, true);

    OptionalNonBlockingHelper nbh(qs, true, xsink);
    if (*xsink) {
        return QSE_SSL_ERR;
    }

    if (retry_events) {
        xsink->raiseException("SOCKET-SSL-ERROR", "cannot shut down TLS during an incomplete TLS operation");
        return QSE_SSL_ERR;
    }
    auto* wire = wireTls();
    if (wire->staged) {
        int rc = wire->drainStaged(xsink);
        if (rc) {
            return rc;
        }
    }
    ERR_clear_error();
    int rc = SSL_shutdown(ssl);
    if (rc < 0) {
        int err = SSL_get_error(ssl, rc);
        switch (err) {
            case SSL_ERROR_WANT_READ:
                return SOCK_POLLIN;
            case SSL_ERROR_WANT_WRITE:
                return SOCK_POLLOUT;
            case SSL_ERROR_SYSCALL:
                return sysCallError(xsink, rc, "shutdownSSL", "SSL_shutdown");
            default:
                break;
        }
        if (sslError(xsink, "shutdownSSL", "SSL_shutdown", true)) {
            return QSE_SSL_ERR;
        }
    }

    return 0;
}

int SSLSocketHelper::sysCallError(ExceptionSink* xsink, int rc, const char* mname, const char* ssl_func) {
     if (!sslError(xsink, mname, ssl_func)) {
        if (!rc) {
            xsink->raiseException("SOCKET-SSL-ERROR", "error in Socket::%s(): the openssl library reported an " \
                "EOF condition that violates the SSL protocol while calling %s()", mname, ssl_func);
        } else if (rc == -1) {
            xsink->raiseErrnoException("SOCKET-SSL-ERROR", sock_get_error(), "error in Socket::%s(): the " \
                "openssl library reported an I/O error while calling %s()", mname, ssl_func);

#ifdef ECONNRESET
            // close the socket if connection reset received
            // do not access "this" after the connection is closed since the SSLSocketHelper has been deleted
            if (qs.isOpen() && sock_get_error() == ECONNRESET)
                qore_socket_close_private_from_controller(&qs);
#endif
        } else {
            xsink->raiseException("SOCKET-SSL-ERROR", "error in Socket::%s(): the openssl library reported " \
                "error code %d in %s() but the error queue is empty", mname, rc, ssl_func);
        }
    }

    assert(*xsink);
    return QSE_SSL_ERR;
}

void SSLSocketHelper::sendCloseNotify(int fd) {
    // nothing to send: the alert or a fatal alert was sent already, or the handshake did not complete, in which case
    // SSL_shutdown() sends nothing either
    // after a write that the peer's close or reset made fail (SSL_ERROR_SYSCALL), OpenSSL forbids SSL_shutdown(): no
    // alert is sent, on the client's and on the server's side (a TCP TLS socket has a TLS context of its own and does
    // not resume sessions, so no session cache is affected)
    // A best-effort close must never send close_notify ahead of buffered records or
    // call SSL_shutdown while OpenSSL requires a retry of a different operation.
    if (wireTls()->staged || retry_events) {
        return;
    }
    if (!write_failed.load(std::memory_order_acquire) && !(SSL_get_shutdown(ssl) & SSL_SENT_SHUTDOWN)
            && SSL_is_init_finished(ssl)) {
        // one attempt that cannot block: the write side is closed right after
#ifdef _Q_WINDOWS
        // the blocking mode of a socket cannot be read on Windows: the sockets of the library are non-blocking from
        // their creation (qore_socket_cloexec_nonblock()), and one that it did not create (adopted with
        // QoreSocket(int, ...)) is blocking until it is made non-blocking (qore_socket_private::fd_nonblocking)
        bool restore = !qs.fd_nonblocking.load(std::memory_order_relaxed);
        u_long mode = 1;
        ioctlsocket(fd, FIONBIO, &mode);
#else
        int flags = fcntl(fd, F_GETFL, 0);
        bool restore = flags >= 0 && !(flags & O_NONBLOCK) && !fcntl(fd, F_SETFL, flags | O_NONBLOCK);
#endif
        ERR_clear_error();
        // 0: the alert was sent (the peer's is not awaited); < 0: it could not be sent now, which the error queue
        // must not report to a later TLS call of this thread.
        (void)SSL_shutdown(ssl);
        ERR_clear_error();
#ifdef DEBUG
        qore_dbg_ssl_close_notify_count.fetch_add(1, std::memory_order_relaxed);
#endif
        if (restore) {
#ifdef _Q_WINDOWS
            mode = 0;
            ioctlsocket(fd, FIONBIO, &mode);
#else
            fcntl(fd, F_SETFL, flags);
#endif
        }
    }
    // a layered connection is shut down before the connection that carries it
    if (outer) {
        outer->sendCloseNotify(fd);
    }
}

// returns 0 for success
int SSLSocketHelper::shutdown(ExceptionSink* xsink) {
    if (wireTls()->staged || retry_events) {
        xsink->raiseException("SOCKET-SSL-ERROR", "cannot shut down TLS with incomplete I/O");
        return -1;
    }
    ERR_clear_error();
    if (SSL_shutdown(ssl) < 0) {
        SSLSocketReferenceHelper ssrh(this);
        sslError(xsink, "shutdownSSL", "SSL_shutdown");
        return -1;
    }
    // a layered connection is shut down before the connection that carries it
    if (outer) {
        return outer->shutdown(xsink);
    }
    return 0;
}

const char* SSLSocketHelper::getCipherName() const {
    return SSL_get_cipher_name(ssl);
}

const char* SSLSocketHelper::getCipherVersion() const {
    return SSL_get_cipher_version(ssl);
}

X509* SSLSocketHelper::getPeerCertificate() const {
    return SSL_get_peer_certificate(ssl);
}

long SSLSocketHelper::verifyPeerCertificate() const {
    X509* cert = SSL_get_peer_certificate(ssl);

    if (!cert) {
        return -1;
    }

    X509_free(cert);
    if (verify_setup_failed.load(std::memory_order_acquire)) {
        return X509_V_ERR_APPLICATION_VERIFICATION;
    }
    return SSL_get_verify_result(ssl);
}

my_socket_priv::my_socket_priv(QoreSocket* s, QoreSSLCertificate* c, QoreSSLPrivateKey* p)
        : socket(s), cert(c), pk(p) {
    // Wire the back-pointer so sync I/O helpers can release this
    // mutex during their poll-wait phase.  See qore_socket_private::outer_lock.
    socket->priv->outer_lock = &m;
}

my_socket_priv::my_socket_priv() : socket(new QoreSocket) {
    socket->priv->outer_lock = &m;
}

void my_socket_priv::doDataEvent(int event, int source, const QoreStringNode& str) const {
    socket->priv->do_data_event(event, source, str);
}

void my_socket_priv::doDataEvent(int event, int source, const void* data, size_t size) const {
    socket->priv->do_data_event(event, source, data, size);
}

void my_socket_priv::doHeaderEvent(int event, int source, const QoreHashNode& hdr) const {
    socket->priv->do_header_event(event, source, hdr);
}

void my_socket_priv::doChunkedReadEvent(int event, size_t bytes, size_t total_read, int source) const {
    socket->priv->do_chunked_read(event, bytes, total_read, source);
}

void my_socket_priv::doReadHttpHeaderEvent(int event, const QoreHashNode& hdr, int source) const {
    socket->priv->do_read_http_header(event, &hdr, source);
}

int my_socket_priv::convertHeaderToHash(QoreHashNode& h, QoreString& hdr, ExceptionSink* xsink,
        QoreHashNode* info, bool in_trailers) const {
    // the trailer text is parsed as a C string, which a NUL character would cut off
    if (qore_socket_private::checkHttpHeaderNul(xsink, hdr.c_str(), hdr.size(), "READ-HTTP-CHUNK-ERROR",
            "chunked body trailer")) {
        return -1;
    }
    // the trailer fields are field lines, checked as RFC 9112 requires; an obsolete line folding is replaced with
    // spaces; the lines of a trailer section are read up to CRLF, so a bare LF line end or an empty line in it is
    // refused: the text after it would be lost
    if (qore_socket_private::checkHttpFieldLines(xsink, const_cast<char*>(hdr.c_str()), false, false,
            "READ-HTTP-CHUNK-ERROR", "chunked body trailer", true, true)) {
        return -1;
    }
    QoreHashNode* fields = nullptr;
    if (in_trailers) {
        fields = new QoreHashNode(autoTypeInfo);
        h.setKeyValue("trailers", fields, nullptr);
    }
    socket->priv->convertHeaderToHash(&h, const_cast<char*>(hdr.c_str()), 0, info, nullptr,
        "response-headers-raw", fields, socket->priv->http_fields_at_top_level.load(std::memory_order_relaxed));
    return 0;
}

void my_socket_priv::setHttpFieldsAtTopLevel(bool top_level) const {
    socket->priv->http_fields_at_top_level.store(top_level, std::memory_order_relaxed);
}

bool my_socket_priv::getHttpFieldsAtTopLevel() const {
    return socket->priv->http_fields_at_top_level.load(std::memory_order_relaxed);
}

void my_socket_priv::startHttpChunkedBodyRead() const {
    socket->priv->startHttpChunkedBodyRead();
}

void my_socket_priv::finishHttpChunkedBodyRead() const {
    socket->priv->finishHttpChunkedBodyRead();
}

bool my_socket_priv::unfinishedHttpChunkedBody() const {
    return socket->priv->unfinishedHttpChunkedBody();
}

int my_socket_priv::checkHttpChunkedBodyFinished(ExceptionSink* xsink) const {
    return socket->priv->checkHttpChunkedBodyFinished(xsink);
}

size_t my_socket_priv::httpLinePayloadSize(const char* str, size_t len) {
    return qore_socket_private::httpLinePayloadSize(str, len);
}

bool my_socket_priv::isHttpResponseBodyChunked(QoreValue te) {
    return qore_socket_private::isHttpResponseBodyChunked(te);
}

int my_socket_priv::parseHttpChunkSize(const char* line, size_t len, int64_t& chunk_size, ExceptionSink* xsink) {
    return qore_socket_private::parseHttpChunkSize(line, len, chunk_size, xsink);
}

int64 my_socket_priv::getMaxChunkedBodySize() const {
    return socket->priv->max_chunked_body_size.load(std::memory_order_relaxed);
}

bool my_socket_priv::takeSseGotCr() const {
    AutoLocker al(m);
    bool got_cr = socket->priv->sse_got_cr;
    if (got_cr) {
        socket->priv->sse_got_cr = false;
    }
    return got_cr;
}

void my_socket_priv::setSseGotCr(bool got_cr) const {
    AutoLocker al(m);
    socket->priv->sse_got_cr = got_cr;
}

int my_socket_priv::getSendHttpMessageHeaders(ExceptionSink* xsink, QoreString& hdr, QoreHashNode* info,
        const char* method, const char* path, const char* http_version, const QoreHashNode* headers,
        size_t size, int source) const {
    // the header values are written to the message as C strings, which would be cut at a NUL character
    if (q_check_http_header_values(headers, "SOCKET-SEND-ERROR", xsink)) {
        return -1;
    }
    socket->priv->getSendHttpMessageHeaders(hdr, info, method, path, http_version, headers, size, source);
    return 0;
}

int my_socket_priv::getSendHttpMessageChunkedHeaders(ExceptionSink* xsink, QoreString& hdr, QoreHashNode* info,
        const char* method, const char* path, const char* http_version, const QoreHashNode* headers,
        int source) const {
    // the header values are written to the message as C strings, which would be cut at a NUL character
    if (q_check_http_header_values(headers, "SOCKET-SEND-ERROR", xsink)) {
        return -1;
    }
    hdr.sprintf("%s %s HTTP/%s", method, path && path[0] ? path : "/", http_version);
    if (info) {
        info->setKeyValue("request-uri", new QoreStringNode(hdr), nullptr);
    }
    socket->priv->getSendHttpMessageHeadersCommon(hdr, info, headers, 0, source, false, true);
    return 0;
}

bool my_socket_priv::hasH2SessionForAsyncPoll() const {
    return static_cast<bool>(socket->priv->h2_session);
}

void my_socket_priv::getSendHttpResponseStatusLine(QoreString& hdr, QoreHashNode* info, int code, const char* desc,
        const char* http_version) const {
    hdr.sprintf("HTTP/%s %03d %s", http_version, code, desc);
    if (info) {
        info->setKeyValue("response-uri", new QoreStringNode(hdr), nullptr);
    }
}

int my_socket_priv::getSendHttpResponseHeaders(ExceptionSink* xsink, QoreString& hdr, QoreHashNode* info, int code,
        const char* desc, const char* http_version, const QoreHashNode* headers, size_t size, int source) const {
    // the header values are written to the message as C strings, which would be cut at a NUL character
    if (q_check_http_header_values(headers, "SOCKET-SEND-ERROR", xsink)) {
        return -1;
    }
    getSendHttpResponseStatusLine(hdr, info, code, desc, http_version);
    socket->priv->getSendHttpMessageHeadersCommon(hdr, info, headers, size, source);
    return 0;
}

int my_socket_priv::getSendHttpResponseChunkedHeaders(ExceptionSink* xsink, QoreString& hdr, QoreHashNode* info,
        int code, const char* desc, const char* http_version, const QoreHashNode* headers, int source) const {
    // the header values are written to the message as C strings, which would be cut at a NUL character
    if (q_check_http_header_values(headers, "SOCKET-SEND-ERROR", xsink)) {
        return -1;
    }
    getSendHttpResponseStatusLine(hdr, info, code, desc, http_version);

    socket->priv->getSendHttpMessageHeadersCommon(hdr, info, headers, 0, source, false, true);
    return 0;
}

void my_socket_priv::getSendHttpResponseHeaderBlock(QoreString& hdr, QoreHashNode* info, int code, const char* desc,
        const char* http_version, const QoreHashNode* headers, int source) const {
    getSendHttpResponseStatusLine(hdr, info, code, desc, http_version);
    // size 0 without addsize: a Content-Length header given by the caller is sent as-is, and none is added
    socket->priv->getSendHttpMessageHeadersCommon(hdr, info, headers, 0, source, false, false);
}

int my_socket_priv::checkOpen(ExceptionSink* xsink) {
    // must be called with the lock held
    assert(m.trylock());

    if (checkValid(xsink)) {
        return -1;
    }

    if (!socket->priv->isOpen()) {
        xsink->raiseException("SOCKET-NOT-OPEN", "the underlying socket object is not open, so the operation "
            "cannot continue");
        return -1;
    }

    return 0;
}

int my_socket_priv::checkOpenAndNotSsl(ExceptionSink* xsink) {
    if (checkOpen(xsink)) {
        return -1;
    }

    if (socket->priv->ssl) {
        xsink->raiseException("SOCKET-SSL-CONNECTED", "a TLS/SSL connection has already been established");
        return -1;
    }

    return 0;
}

thread_local constinit qore_socket_private* qore_socket_private::current_socket;

static int q_ssl_verify_accept_all(int preverify_ok, X509_STORE_CTX* x509_ctx) {
    //printd(5, "q_ssl_verify_accept_all() preverify_ok: %d x509_ctx: %p\n", preverify_ok, x509_ctx);
    // issue #3512: get remote certificate if applicable
    qore_socket_private::captureRemoteCert(x509_ctx);
    // accept all certificates
    return 1;
}

static int q_ssl_verify_accept_default(int preverify_ok, X509_STORE_CTX* x509_ctx) {
    printd(5, "q_ssl_verify_accept_default() preverify_ok: %d x509_ctx: %p\n", preverify_ok, x509_ctx);

    // issue #3512: get remote certificate if applicable
    qore_socket_private::captureRemoteCert(x509_ctx);

    // issue #3818: get verbose info for SSL error
    if (!preverify_ok) {
        SSL* ssl = reinterpret_cast<SSL*>(X509_STORE_CTX_get_ex_data(x509_ctx, SSL_get_ex_data_X509_STORE_CTX_idx()));
        qore_socket_private* qs = reinterpret_cast<qore_socket_private*>(SSL_get_ex_data(ssl, qore_ssl_data_index));
        qs->setSslErrorString(q_ssl_get_verify_error_desc(x509_ctx));
    }

    return preverify_ok;
}

static int q_ssl_verify_reject_setup_error(int preverify_ok, X509_STORE_CTX* x509_ctx) {
    printd(5, "q_ssl_verify_reject_setup_error() preverify_ok: %d x509_ctx: %p\n", preverify_ok, x509_ctx);

    // issue #3512: get remote certificate if applicable
    qore_socket_private::captureRemoteCert(x509_ctx);

    if (preverify_ok) {
        X509_STORE_CTX_set_error(x509_ctx, X509_V_ERR_APPLICATION_VERIFICATION);
    }

    SSL* ssl = reinterpret_cast<SSL*>(X509_STORE_CTX_get_ex_data(x509_ctx, SSL_get_ex_data_X509_STORE_CTX_idx()));
    if (ssl) {
        qore_socket_private* qs = reinterpret_cast<qore_socket_private*>(SSL_get_ex_data(ssl, qore_ssl_data_index));
        if (qs) {
            qs->setSslErrorString(new QoreStringNode("TLS certificate verification setup failed"));
        }
    }

    return 0;
}

QoreStringNode* q_ssl_get_verify_error_desc(X509_STORE_CTX* x509_ctx) {
    X509* err_cert = X509_STORE_CTX_get_current_cert(x509_ctx);
    int err = X509_STORE_CTX_get_error(x509_ctx);
    int depth = X509_STORE_CTX_get_error_depth(x509_ctx);

    SimpleRefHolder<QoreStringNode> ssl_err(new QoreStringNodeMaker("verify error %d depth %d: %s", err, depth,
        X509_verify_cert_error_string(err)));
    // OpenSSL can report an error without a current certificate
    if (!err_cert) {
        return ssl_err.release();
    }

    char buf[256];
    X509_NAME_oneline(X509_get_subject_name(err_cert), buf, 256);
    ssl_err->sprintf(": %s", buf);

    // At this point, err contains the last verification error
    if (err == X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT) {
        X509_NAME_oneline(X509_get_issuer_name(err_cert), buf, 256);
        ssl_err->sprintf(", issuer: %s", buf);
    }
    return ssl_err.release();
}

int SSLSocketHelper::setVerifyMode(int mode, bool accept_all_certs, const std::string& target) {
    printd(5, "SSLSocketHelper::setVerifyMode() mode: %d accept_all_certs: %d target: %s\n", mode,
        (int)accept_all_certs, target.c_str());
    int rc = 0;
    if (mode != SSL_VERIFY_NONE && !accept_all_certs) {
        if (QoreSSLTrustStore* ts = qs.getEffectiveTrustStore()) {
            // an in-memory trust store: the connection takes a reference of its own on the shared, immutable store;
            // no file is read and the environment is not consulted (qoretechnologies/qore#7248); that of the CA
            // locations read under a sandbox policy otherwise (qore#7518)
            if (ts->applyTo(ssl)) {
                rc = -1;
            }
        } else if (!qs.ssl_ca_file.empty() || !qs.ssl_ca_path.empty()) {
            // the configured CA certificates are trusted instead of the default CAs
            if (!SSL_CTX_load_verify_locations(ctx, qs.ssl_ca_file.empty() ? nullptr : qs.ssl_ca_file.c_str(),
                    qs.ssl_ca_path.empty() ? nullptr : qs.ssl_ca_path.c_str())) {
                rc = -1;
            }
        } else {
            // issue #3818: load default CAs; OpenSSL reads the SSL_CERT_FILE and SSL_CERT_DIR environment variables
            QoreEnvironmentReadLock env_lock;
            SSL_CTX_set_default_verify_paths(ctx);
        }

        if (!rc) {
            // issue #3808: enable hostname validation with certificate validation, otherwise all valid certificates
            // are accepted, even if the hostname does not match; see:
            // https://gist.github.com/theopolis/aeaa8e4808f6b09328dd6996a2ed6c34
            SSL_set_hostflags(ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
            if (!qore_ssl_set1_host(ssl, target.c_str())) {
                // the name is not a valid DNS name or IP address for OpenSSL (OpenSSL 4.0 refuses some names that
                // earlier versions take, such as a fully qualified name with its trailing dot); the connection must
                // fail, as without the expected host any certificate issued by a trusted CA would be accepted
                // (qore#8464)
                rc = VERIFY_HOST_ERROR;
            }
        }
    }

    verify_setup_failed.store(rc != 0, std::memory_order_release);
    if (rc) {
        // fail closed: refuse any subsequent certificate verification on this session rather than verifying without
        // the requested host name or CA configuration (qore#8538)
        SSL_set_verify(ssl, mode, q_ssl_verify_reject_setup_error);
    } else {
        SSL_set_verify(ssl, mode, accept_all_certs ? q_ssl_verify_accept_all : q_ssl_verify_accept_default);
    }
    return rc;
}

int SSLSocketHelper::applyVerifyMode(ExceptionSink* xsink, const char* mname, int mode, bool accept_all_certs,
        const std::string& target) {
    SSLSocketReferenceHelper ssrh(this);
    QoreOpenSSLErrorScope err_scope;
    int rc = setVerifyMode(mode, accept_all_certs, target);
    if (!rc) {
        return 0;
    }
    if (xsink) {
        if (rc == VERIFY_HOST_ERROR) {
            xsink->raiseException("SOCKET-SSL-ERROR", "error in Socket::%s(): OpenSSL cannot set the host name '%s' "
                "as the host that the certificate of the peer must be valid for", mname, target.c_str());
        } else {
            sslError(xsink, mname, qs.getEffectiveTrustStore() ? "SSL_set1_verify_cert_store"
                : "SSL_CTX_load_verify_locations", true, SslCall::Setup);
            assert(*xsink);
        }
    }
    return -1;
}

int SSLSocketHelper::reapplyVerifyMode(ExceptionSink* xsink, const char* mname) {
    SSLSocketReferenceHelper ssrh(this);
    assert(ssl);
    int mode;
    if (SSL_is_server(ssl)) {
        // the process-wide mode applies to client connections only
        mode = qs.ssl_verify_mode;
    } else {
        mode = getClientVerifyMode(xsink, mname);
        if (mode < 0) {
            // fail closed, as when the settings cannot be applied (qore#8538): the session must not keep a
            // verification that the settings of the socket refuse
            verify_setup_failed.store(true, std::memory_order_release);
            SSL_set_verify(ssl, SSL_VERIFY_PEER, q_ssl_verify_reject_setup_error);
            return -1;
        }
    }
    // the host is the one that the session was set up with: setServer() uses client_target, setClient() the
    // client verification host
    return applyVerifyMode(xsink, mname, mode, qs.ssl_accept_all_certs,
        SSL_is_server(ssl) ? qs.client_target : qs.getClientVerifyHost());
}

#ifdef DEBUG
int SSLSocketHelper::dbgInvokeVerifyCallback(int preverify_ok, bool& has_callback, int& out_error,
        ExceptionSink* xsink) {
    SSLSocketReferenceHelper ssrh(this);
    auto cb = SSL_get_verify_callback(ssl);
    if (!cb) {
        has_callback = false;
        out_error = X509_V_OK;
        return preverify_ok;
    }
    has_callback = true;
    std::unique_ptr<X509, decltype(&X509_free)> peer_cert(SSL_get_peer_certificate(ssl), &X509_free);
    std::unique_ptr<X509_STORE_CTX, decltype(&X509_STORE_CTX_free)> x509_ctx(
        X509_STORE_CTX_new(), &X509_STORE_CTX_free);
    if (!x509_ctx) {
        xsink->raiseException("DEBUG-ERROR", "X509_STORE_CTX_new() failed");
        return -1;
    }
    if (!X509_STORE_CTX_init(x509_ctx.get(), nullptr, peer_cert.get(), nullptr)) {
        xsink->raiseException("DEBUG-ERROR", "X509_STORE_CTX_init() failed");
        return -1;
    }
    X509_STORE_CTX_set_ex_data(x509_ctx.get(), SSL_get_ex_data_X509_STORE_CTX_idx(), ssl);
    int rv = cb(preverify_ok, x509_ctx.get());
    out_error = X509_STORE_CTX_get_error(x509_ctx.get());
    return rv;
}

int SSLSocketHelper::dbgReverifyPeer(int& out_error, ExceptionSink* xsink) {
    SSLSocketReferenceHelper ssrh(this);
    QoreOpenSSLErrorScope err_scope;
    out_error = X509_V_OK;
    std::unique_ptr<X509, decltype(&X509_free)> peer_cert(SSL_get_peer_certificate(ssl), &X509_free);
    if (!peer_cert) {
        return -1;
    }
    // the store that OpenSSL verifies the peer with: the one set on the session (an in-memory trust store), else that
    // of its context (the CA locations or the default CAs)
    X509_STORE* store = nullptr;
    SSL_get0_verify_cert_store(ssl, &store);
    if (!store) {
        store = SSL_CTX_get_cert_store(SSL_get_SSL_CTX(ssl));
    }
    std::unique_ptr<X509_STORE_CTX, decltype(&X509_STORE_CTX_free)> x509_ctx(X509_STORE_CTX_new(),
        &X509_STORE_CTX_free);
    if (!x509_ctx) {
        xsink->raiseException("DEBUG-ERROR", "X509_STORE_CTX_new() failed");
        return -1;
    }
    // the chain that the peer sent; for a client, it starts with the peer's certificate
    if (!X509_STORE_CTX_init(x509_ctx.get(), store, peer_cert.get(), SSL_get_peer_cert_chain(ssl))) {
        xsink->raiseException("DEBUG-ERROR", "X509_STORE_CTX_init() failed");
        return -1;
    }
    // the purpose and trust settings of a client verifying a server, or of a server verifying a client, then the
    // session's own parameters (its host name or IP address, depth and flags), as ssl_verify_cert_chain() sets them
    X509_STORE_CTX_set_default(x509_ctx.get(), SSL_is_server(ssl) ? "ssl_client" : "ssl_server");
    if (!X509_VERIFY_PARAM_set1(X509_STORE_CTX_get0_param(x509_ctx.get()), SSL_get0_param(ssl))) {
        xsink->raiseException("DEBUG-ERROR", "X509_VERIFY_PARAM_set1() failed");
        return -1;
    }
    int rv = X509_verify_cert(x509_ctx.get());
    out_error = X509_STORE_CTX_get_error(x509_ctx.get());
    return rv > 0 ? 1 : 0;
}
#endif

bool SSLSocketHelper::captureRemoteCert() const {
    if (!qore_socket_private::current_socket && qs.ssl_capture_remote_cert) {
        qore_socket_private::current_socket = &qs;
        //printd(5, "SSLSocketHelper::captureRemoteCert() priv: %p current_sock: %p\n", &qs, &qs);
        return true;
    }
    //printd(5, "SSLSocketHelper::captureRemoteCert() priv: %p FALSE\n", &qs);
    return false;
}

void SSLSocketHelper::clearRemoteCertContext() const {
    assert(qore_socket_private::current_socket == &qs);
    qore_socket_private::current_socket = nullptr;
    //printd(5, "SSLSocketHelper::clearRemoteCertContext()\n");
}

SSLSocketReferenceHelper::SSLSocketReferenceHelper(SSLSocketHelper* s, bool set_thread_context) : s(s) {
    s->ref();
#ifdef DEBUG
    s->dbg_call_refs.fetch_add(1, std::memory_order_relaxed);
#endif
    if (set_thread_context && s->captureRemoteCert()) {
        context_saved = true;
    }
}

SSLSocketReferenceHelper::~SSLSocketReferenceHelper() {
    if (context_saved) {
        s->clearRemoteCertContext();
    }
#ifdef DEBUG
    s->dbg_call_refs.fetch_sub(1, std::memory_order_relaxed);
#endif
    s->deref();
}

SocketSource::SocketSource() : priv(new qore_socketsource_private) {
}

SocketSource::~SocketSource() {
   delete priv;
}

QoreStringNode* SocketSource::takeAddress() {
   QoreStringNode* addr = priv->address;
   priv->address = 0;
   return addr;
}

QoreStringNode* SocketSource::takeHostName() {
   QoreStringNode* host = priv->hostname;
   priv->hostname = 0;
   return host;
}

const char* SocketSource::getAddress() const {
   return priv->address ? priv->address->c_str() : 0;
}

const char* SocketSource::getHostName() const {
   return priv->hostname ? priv->hostname->c_str() : 0;
}

void qore_socket_source_ops::setAllImpl(SocketSource* b, QoreObject *o, ExceptionSink* xsink) {
   return b->priv->setAll(o, xsink);
}

static int qore_cares_library_init(ExceptionSink* xsink) {
    static std::once_flag init_once;
    static int init_status = ARES_SUCCESS;
    std::call_once(init_once, []() {
        init_status = ares_library_init(ARES_LIB_INIT_ALL);
    });
    if (init_status != ARES_SUCCESS) {
        if (xsink) {
            xsink->raiseException("QOREADDRINFO-GETINFO-ERROR", "c-ares initialization failed: %s",
                ares_strerror(init_status));
        }
        return -1;
    }
    return 0;
}

void qore_network_init_once() {
    // the one-time initializations of the network code run when the library is initialized, so that a child process
    // created with fork() cannot inherit one that another thread was running (its guard would stay in progress in the
    // child forever; see QoreForkHandlers.h); a c-ares failure is reported when a name is first resolved
    qore_cares_library_init(nullptr);
    SSLSocketHelper::initLibrary();
    qore_quic_init_once();
}

#ifdef DEBUG
std::atomic<int> qore_dbg_cares_lost_query_count{0};

//! guards @ref qore_dbg_cares_servers
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> qore_dbg_cares_servers_lock_storage;
static std::mutex& qore_dbg_cares_servers_lock = qore_dbg_cares_servers_lock_storage.value;
//! the DNS servers of the c-ares channels made from now on; empty for the system's servers
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::string> qore_dbg_cares_servers_storage;
static std::string& qore_dbg_cares_servers = qore_dbg_cares_servers_storage.value;

std::string qore_dbg_cares_set_servers(const std::string& servers) {
    std::lock_guard<std::mutex> lg(qore_dbg_cares_servers_lock);
    std::string prev = std::move(qore_dbg_cares_servers);
    qore_dbg_cares_servers = servers;
    return prev;
}

//! the query options of the c-ares channels made from now on that ask the servers of qore_dbg_cares_set_servers();
//! under qore_dbg_cares_servers_lock
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreDbgCaresQueryOptions> qore_dbg_cares_query_options_storage;
static QoreDbgCaresQueryOptions& qore_dbg_cares_query_options = qore_dbg_cares_query_options_storage.value;

QoreDbgCaresQueryOptions qore_dbg_cares_set_query_options(const QoreDbgCaresQueryOptions& opts) {
    std::lock_guard<std::mutex> lg(qore_dbg_cares_servers_lock);
    QoreDbgCaresQueryOptions prev = std::move(qore_dbg_cares_query_options);
    qore_dbg_cares_query_options = opts;
    return prev;
}

//! the transport of the c-ares channels made from now on that ask the servers of qore_dbg_cares_set_servers(); under
//! qore_dbg_cares_servers_lock
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreDbgCaresLocalTransport> qore_dbg_cares_local_transport_storage;
static QoreDbgCaresLocalTransport& qore_dbg_cares_local_transport = qore_dbg_cares_local_transport_storage.value;

//! the sends of c-ares on a TCP socket whose connection was not made yet (qore#7918)
static std::atomic<int64> qore_dbg_cares_unconnected_sends{0};

int64 qore_dbg_cares_get_unconnected_sends(bool reset) {
    return reset ? qore_dbg_cares_unconnected_sends.exchange(0) : qore_dbg_cares_unconnected_sends.load();
}

QoreDbgCaresLocalTransport qore_dbg_cares_set_local_transport(const QoreDbgCaresLocalTransport& transport) {
    std::lock_guard<std::mutex> lg(qore_dbg_cares_servers_lock);
    QoreDbgCaresLocalTransport prev = qore_dbg_cares_local_transport;
    qore_dbg_cares_local_transport = transport;
    return prev;
}

//! guards @ref qore_dbg_cares_hosts_file
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> qore_dbg_cares_hosts_file_lock_storage;
static std::mutex& qore_dbg_cares_hosts_file_lock = qore_dbg_cares_hosts_file_lock_storage.value;
//! the hosts file of the name lookups started from now on; empty for the system's hosts file
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::string> qore_dbg_cares_hosts_file_storage;
static std::string& qore_dbg_cares_hosts_file = qore_dbg_cares_hosts_file_storage.value;

std::string qore_dbg_cares_set_hosts_file(const std::string& path) {
    std::lock_guard<std::mutex> lg(qore_dbg_cares_hosts_file_lock);
    std::string prev = std::move(qore_dbg_cares_hosts_file);
    qore_dbg_cares_hosts_file = path;
    return prev;
}
#endif

//! Returns the hosts file that dbg_cares_set_hosts_file() set for the name lookups started from now on, if any
static std::string qore_cares_debug_hosts_file() {
#ifdef DEBUG
    std::lock_guard<std::mutex> lg(qore_dbg_cares_hosts_file_lock);
    return qore_dbg_cares_hosts_file;
#else
    return std::string();
#endif
}

//! Returns the hosts file that c-ares reads, or an empty string if it is not a file with a fixed path
/** c-ares reads the file named by the channel's \c ARES_OPT_HOSTS_FILE option if set, otherwise \c /etc/hosts
    (\c CARES_HOSTS is read only with \c ARES_AI_ENVHOSTS, which %Qore does not use).  On Windows, c-ares finds the
    file in the registry.

    @param debug_hosts_file the file set with dbg_cares_set_hosts_file(), if any
*/
static std::string qore_cares_hosts_file(const std::string& debug_hosts_file) {
    if (!debug_hosts_file.empty()) {
        return debug_hosts_file;
    }
#ifdef _Q_WINDOWS
    return std::string();
#else
    return "/etc/hosts";
#endif
}

//! Returns true if the name is a localhost name (RFC 6761 section 6.3), as c-ares ares_is_localhost() decides
static bool qore_is_localhost_name(const std::string& name) {
    static constexpr char suffix[] = ".localhost";
    static constexpr size_t suffix_len = sizeof(suffix) - 1;
    return !strcasecmp(name.c_str(), "localhost")
        || (name.size() >= suffix_len && !strcasecmp(name.c_str() + name.size() - suffix_len, suffix));
}

//! Reads the addresses that a hosts file gives a name
/** Each line of a hosts file is an address followed by its names, separated by blanks; a \c '#' starts a comment.
    Names are compared without regard to case, as c-ares and the system resolver do.  A file that cannot be read gives
    no addresses.

    @param path the hosts file
    @param name the name looked up
    @param addrs the addresses of the name, in the order of the file
*/
static void qore_hosts_file_addresses(const std::string& path, const std::string& name,
        std::vector<QoreHostsFileAddress>& addrs) {
    // read with a descriptor that never takes a standard descriptor number: this runs on the async I/O threads,
    // whatever code started the lookup (qore#8540)
    std::string contents;
    if (!qore_read_file_internal(path.c_str(), contents)) {
        return;
    }
    std::istringstream f(contents);
    static constexpr char blanks[] = " \t\r\v\f";
    std::string line;
    while (std::getline(f, line)) {
        size_t comment = line.find('#');
        if (comment != std::string::npos) {
            line.erase(comment);
        }
        size_t start = line.find_first_not_of(blanks);
        if (start == std::string::npos) {
            continue;
        }
        size_t end = line.find_first_of(blanks, start);
        std::string addr_str = line.substr(start, end == std::string::npos ? std::string::npos : end - start);
        // an IPv6 address may have a zone index, which does not change the address compared
        size_t zone = addr_str.find('%');
        if (zone != std::string::npos) {
            addr_str.erase(zone);
        }
        QoreHostsFileAddress a;
        if (inet_pton(AF_INET, addr_str.c_str(), a.addr) == 1) {
            a.family = AF_INET;
        } else if (inet_pton(AF_INET6, addr_str.c_str(), a.addr) == 1) {
            a.family = AF_INET6;
        } else {
            continue;
        }
        while (end != std::string::npos) {
            start = line.find_first_not_of(blanks, end);
            if (start == std::string::npos) {
                break;
            }
            end = line.find_first_of(blanks, start);
            size_t len = (end == std::string::npos ? line.size() : end) - start;
            if (len == name.size() && !strncasecmp(line.c_str() + start, name.c_str(), len)) {
                addrs.push_back(a);
                break;
            }
        }
    }
}

//! Returns true if a resolved address is one that the hosts file gives the name
static bool qore_hosts_file_has_address(const std::vector<QoreHostsFileAddress>& hosts_addrs,
        const SocketResolvedAddrInfo& ai) noexcept {
    const unsigned char* addr;
    int family = ai.family;
    if (family == AF_INET) {
        addr = reinterpret_cast<const unsigned char*>(&reinterpret_cast<const struct sockaddr_in*>(&ai.addr)->sin_addr);
    } else if (family == AF_INET6) {
        const struct in6_addr* a6 = &reinterpret_cast<const struct sockaddr_in6*>(&ai.addr)->sin6_addr;
        addr = reinterpret_cast<const unsigned char*>(a6);
        // an IPv4-mapped address (AI_V4MAPPED) is the IPv4 address of the file
        if (IN6_IS_ADDR_V4MAPPED(a6)) {
            family = AF_INET;
            addr += 12;
        }
    } else {
        return false;
    }
    size_t len = family == AF_INET ? 4 : 16;
    for (const QoreHostsFileAddress& h : hosts_addrs) {
        if (h.family == family && !memcmp(h.addr, addr, len)) {
            return true;
        }
    }
    return false;
}

//! The storage of the debug options of a c-ares channel, which must stay valid until the channel is made
struct QoreCaresDebugOptionStorage {
    std::vector<std::string> domains;
    std::vector<char*> domain_ptrs;
#ifdef DEBUG
    //! the transport of the channel's UDP sockets (see qore_dbg_cares_set_local_transport())
    QoreDbgCaresLocalTransport transport;
#endif
};

//! Returns the DNS servers that dbg_cares_set_servers() set for new c-ares channels, if any
/** With servers set, the channel is also given the query options of dbg_cares_set_query_options(): by default a
    timeout of a second and three tries, so that a lookup that a test makes does not depend on the options of the
    host's resolver configuration, and the search domains and \c ndots option if the test set them; the transport of
    qore_dbg_cares_set_local_transport(), if any, is returned in \a storage for qore_cares_debug_transport().

    @param options the options of the channel to make
    @param optmask the mask of the options set in \a options
    @param storage the storage of the options, which must stay valid until the channel is made
*/
static std::string qore_cares_debug_servers(struct ares_options& options, int& optmask,
        QoreCaresDebugOptionStorage& storage) {
#ifdef DEBUG
    std::string servers;
    QoreDbgCaresQueryOptions opts;
    {
        std::lock_guard<std::mutex> lg(qore_dbg_cares_servers_lock);
        servers = qore_dbg_cares_servers;
        opts = qore_dbg_cares_query_options;
        if (!servers.empty()) {
            storage.transport = qore_dbg_cares_local_transport;
        }
    }
    if (!servers.empty()) {
        options.timeout = opts.timeout_ms;
        options.tries = opts.tries;
        optmask |= ARES_OPT_TIMEOUTMS | ARES_OPT_TRIES;
#ifdef ARES_OPT_MAXTIMEOUTMS
        // c-ares (1.32 and later) caps the timeout of a query with its maximum timeout, 5 s by default, which would
        // cut a longer timeout that a test sets (qore#7119)
        options.maxtimeout = opts.timeout_ms > 5000 ? opts.timeout_ms : 5000;
        optmask |= ARES_OPT_MAXTIMEOUTMS;
#endif
        if (opts.domains_set) {
            storage.domains = std::move(opts.domains);
            for (std::string& d : storage.domains) {
                storage.domain_ptrs.push_back(&d[0]);
            }
            options.domains = storage.domain_ptrs.empty() ? nullptr : storage.domain_ptrs.data();
            options.ndomains = static_cast<int>(storage.domain_ptrs.size());
            optmask |= ARES_OPT_DOMAINS;
        }
        if (opts.ndots >= 0) {
            options.ndots = opts.ndots;
            optmask |= ARES_OPT_NDOTS;
        }
        if (!opts.query_cache) {
            // a maximum TTL of 0 disables the query cache
            options.qcache_max_ttl = 0;
            optmask |= ARES_OPT_QUERY_CACHE;
        }
        if (opts.udp_max_queries > 0) {
            // a new UDP socket after this many queries: a lookup's queries in sockets of their own
            options.udp_max_queries = opts.udp_max_queries;
            optmask |= ARES_OPT_UDP_MAX_QUERIES;
        }
        if (opts.use_vc) {
            // the queries go over TCP; EDNS, which c-ares sets without flags, is kept
            options.flags = ARES_FLAG_EDNS | ARES_FLAG_USEVC;
            optmask |= ARES_OPT_FLAGS;
        }
    }
    return servers;
#else
    return std::string();
#endif
}

#if ARES_VERSION >= 0x012200
//! Gives the socket functions of a channel the transport that qore_cares_debug_servers() returned, if any
static void qore_cares_debug_transport(QoreCaresSockets& sockets, const QoreCaresDebugOptionStorage& storage) {
#ifdef DEBUG
    if (storage.transport.peer) {
        sockets.setDbgLocalTransport(storage.transport.peer, storage.transport.arg);
    }
#endif
}
#endif

//! Creates a c-ares channel; returns an ARES_* status
/** c-ares reads the LOCALDOMAIN and RES_OPTIONS environment variables when it creates a channel, so the environment
    must not change meanwhile.  On macOS it also loads and unloads libSystem with dlopen() and dlclose() to read the
    DNS configuration, which wait for the lock of the dynamic linker; fork() takes that lock before it runs the fork
    handlers, so a fork handler must not wait for the hold taken here.  A QoreEnvironmentReadLock is such a hold: it
    excludes changes to the environment, and fork() does not wait for it (see design/fork-handlers.md).

    @param channel the channel created
    @param options the options of the channel
    @param optmask the mask of the options set in \a options
*/
static int qore_cares_init_channel(ares_channel_t** channel, struct ares_options* options, int optmask) {
    QoreEnvironmentReadLock env_lock;
#ifdef DEBUG
    // the lock-order probe of the tests found a cycle with fork()
    if (qore_dbg_fork_cares_channel_setup()) {
        return ARES_ECANCELLED;
    }
#endif
    return ares_init_options(channel, options, optmask);
}

//! Makes a new c-ares channel ask the DNS servers that qore_cares_debug_servers() returned; returns an ARES_* status
static int qore_cares_set_debug_servers(ares_channel_t* channel, const std::string& servers) {
    return servers.empty() ? ARES_SUCCESS : ares_set_servers_ports_csv(channel, servers.c_str());
}

//! The number of times a lookup is started again after c-ares lost its query before it fails
static constexpr unsigned QORE_CARES_MAX_LOST_QUERY_RESTARTS = 3;

QoreSharedDescriptor::~QoreSharedDescriptor() {
    if (close_on_release) {
        qore_socket_private::closeDescriptor(fd);
    }
}

namespace {
//! The owned descriptors that holds can be taken of, by number; see qore_owned_descriptor_create()
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> qore_owned_fd_lock_storage;
std::mutex& qore_owned_fd_lock = qore_owned_fd_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<int, std::weak_ptr<QoreSharedDescriptor>>> qore_owned_fds_storage;
std::unordered_map<int, std::weak_ptr<QoreSharedDescriptor>>& qore_owned_fds = qore_owned_fds_storage.value;
}

std::shared_ptr<QoreSharedDescriptor> qore_owned_descriptor_create(int fd) {
    std::shared_ptr<QoreSharedDescriptor> rv = std::make_shared<QoreSharedDescriptor>(fd);
    std::lock_guard<std::mutex> lg(qore_owned_fd_lock);
    qore_owned_fds[fd] = rv;
    // the last of the owner and the holds closes the descriptor; set once nothing can throw any more, so the caller
    // still has the descriptor to close when this function throws
    rv->close_on_release = true;
    return rv;
}

void qore_owned_descriptor_release(std::shared_ptr<QoreSharedDescriptor>& fd) {
    if (!fd) {
        return;
    }
    // no hold can be taken any more; the descriptor is closed now if no hold exists, or by the last hold
    std::lock_guard<std::mutex> lg(qore_owned_fd_lock);
    auto it = qore_owned_fds.find(fd->fd);
    if (it != qore_owned_fds.end() && it->second.lock() == fd) {
        qore_owned_fds.erase(it);
    }
    fd.reset();
}

std::shared_ptr<void> qore_owned_descriptor_hold(int fd) {
    std::lock_guard<std::mutex> lg(qore_owned_fd_lock);
    auto it = qore_owned_fds.find(fd);
    if (it == qore_owned_fds.end()) {
        return nullptr;
    }
    return it->second.lock();
}

std::shared_ptr<QoreSharedDescriptor> qore_owned_descriptor_adopt(std::shared_ptr<QoreSharedDescriptor>& fd) {
    std::shared_ptr<QoreSharedDescriptor> rv = std::move(fd);
    if (!rv) {
        return rv;
    }
    std::lock_guard<std::mutex> lg(qore_owned_fd_lock);
    auto it = qore_owned_fds.find(rv->fd);
    if (it != qore_owned_fds.end() && it->second.lock() == rv) {
        qore_owned_fds.erase(it);
    }
    // the socket closes its descriptor itself; it sets the flag again when it gives it up while it is used
    rv->close_on_release = false;
    return rv;
}

#if ARES_VERSION >= 0x012200
QoreCaresSockets::~QoreCaresSockets() {
    // c-ares closes the channel's sockets when it destroys the channel, which the resolvers do before this object is
    // destroyed; any socket left is released here
    for (auto& [fd, owned] : fds) {
        qore_owned_descriptor_release(owned);
    }
}

int QoreCaresSockets::install(ares_channel_t* channel) {
#ifdef _Q_WINDOWS
    return ARES_SUCCESS;
#else
    static const struct ares_socket_functions_ex funcs = {
        1, ARES_SOCKFUNC_FLAG_NONBLOCKING,
        asocket, aclose, asetsockopt, aconnect, arecvfrom, asendto, agetsockname, abind, aif_nametoindex,
        aif_indextoname,
    };
    return ares_set_socket_functions_ex(channel, &funcs, this);
#endif
}

#ifndef _Q_WINDOWS
ares_socket_t QoreCaresSockets::asocket(int domain, int type, int protocol, void* user_data) {
    QoreCaresSockets* self = static_cast<QoreCaresSockets*>(user_data);
    int fd;
#ifdef DEBUG
    // a UDP socket of a test's channel is one end of a socketpair (see setDbgLocalTransport())
    if (self->dbg_local_peer && type == SOCK_DGRAM) {
        int sv[2];
        // both ends close-on-exec atomically where the system has SOCK_CLOEXEC (qore#8641)
#ifdef SOCK_CLOEXEC
        if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, sv)) {
            return ARES_SOCKET_BAD;
        }
#else
        if (socketpair(AF_UNIX, SOCK_DGRAM, 0, sv)) {
            return ARES_SOCKET_BAD;
        }
#endif
        // the end of the test is closed on exec too; this end is set up below
        if (fcntl(sv[1], F_SETFD, FD_CLOEXEC) < 0) {
            int err = errno;
            ::close(sv[0]);
            ::close(sv[1]);
            errno = err;
            return ARES_SOCKET_BAD;
        }
        try {
            std::lock_guard<std::mutex> lg(self->lock);
            self->dbg_local_addrs[sv[0]] = {{}, 0};
        } catch (...) {
            ::close(sv[0]);
            ::close(sv[1]);
            errno = ENOMEM;
            return ARES_SOCKET_BAD;
        }
        // the other end belongs to the test from now on
        self->dbg_local_peer(sv[1], self->dbg_local_peer_arg);
        fd = sv[0];
    } else
#endif
    {
        // close-on-exec when it is created, so that a program that another thread starts meanwhile does not
        // inherit it (qore#8641), and never on a standard descriptor number, whether a sandbox was activated or not:
        // the resolver's socket is the library's own (qore#8533, qore#8540)
        fd = qore_socket_cloexec_internal(domain, type, protocol);
    }
    if (fd < 0) {
        return ARES_SOCKET_BAD;
    }
    // non-blocking and closed on exec, as c-ares makes its sockets; no SIGPIPE on a write to a closed connection
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        int err = errno;
#ifdef DEBUG
        self->dbgForgetLocal(fd);
#endif
        ::close(fd);
        errno = err;
        return ARES_SOCKET_BAD;
    }
#ifdef SO_NOSIGPIPE
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    // c-ares sends each query at once over TCP, as its own socket function does
    if (type == SOCK_STREAM) {
        int nodelay = 1;
        if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof nodelay)) {
            int err = errno;
            ::close(fd);
            errno = err;
            return ARES_SOCKET_BAD;
        }
    }
    // nothing may be thrown into c-ares
    std::shared_ptr<QoreSharedDescriptor> owned;
    try {
        owned = qore_owned_descriptor_create(fd);
    } catch (...) {
#ifdef DEBUG
        self->dbgForgetLocal(fd);
#endif
        ::close(fd);
        errno = ENOMEM;
        return ARES_SOCKET_BAD;
    }
    try {
        std::lock_guard<std::mutex> lg(self->lock);
        self->fds[fd] = owned;
    } catch (...) {
#ifdef DEBUG
        self->dbgForgetLocal(fd);
#endif
        qore_owned_descriptor_release(owned);
        errno = ENOMEM;
        return ARES_SOCKET_BAD;
    }
    return fd;
}

int QoreCaresSockets::aclose(ares_socket_t sock, void* user_data) {
    QoreCaresSockets* self = static_cast<QoreCaresSockets*>(user_data);
    // nothing may be thrown into c-ares; a socket that cannot be given up is closed by its last reference, which an
    // I/O thread that holds it keeps
    try {
        std::shared_ptr<QoreSharedDescriptor> owned;
        {
            std::lock_guard<std::mutex> lg(self->lock);
            auto it = self->fds.find(sock);
            if (it != self->fds.end()) {
                owned = std::move(it->second);
                self->fds.erase(it);
            }
#ifdef DEBUG
            self->dbg_local_addrs.erase(sock);
#endif
        }
        if (!owned) {
            return ::close(sock);
        }
        // an async I/O thread that has the socket registered as an extra fd closes it when it has removed it
        qore_owned_descriptor_release(owned);
    } catch (...) {
        errno = EIO;
        return -1;
    }
    return 0;
}

int QoreCaresSockets::asetsockopt(ares_socket_t sock, ares_socket_opt_t opt, const void* val,
        ares_socklen_t val_size, void* user_data) {
    // the options as c-ares's own socket functions set them
    switch (opt) {
        case ARES_SOCKET_OPT_SENDBUF_SIZE:
            return setsockopt(sock, SOL_SOCKET, SO_SNDBUF, val, val_size);
        case ARES_SOCKET_OPT_RECVBUF_SIZE:
            return setsockopt(sock, SOL_SOCKET, SO_RCVBUF, val, val_size);
#ifdef SO_BINDTODEVICE
        case ARES_SOCKET_OPT_BIND_DEVICE:
            return setsockopt(sock, SOL_SOCKET, SO_BINDTODEVICE, val, val_size);
#endif
        case ARES_SOCKET_OPT_TCP_FASTOPEN:
            // TCP Fast Open for DNS over TCP (RFC 7413, RFC 7766 section 7): with a socket option on Linux, with
            // connectx() on macOS (see aconnect())
            if (val_size != sizeof(ares_bool_t)) {
                errno = EINVAL;
                return -1;
            }
#if defined(__linux__) && defined(TCP_FASTOPEN_CONNECT)
            {
                int on = *static_cast<const ares_bool_t*>(val) ? 1 : 0;
                return setsockopt(sock, IPPROTO_TCP, TCP_FASTOPEN_CONNECT, &on, sizeof on);
            }
#elif defined(__APPLE__)
            return 0;
#else
            errno = ENOSYS;
            return -1;
#endif
        default:
            // not supported: c-ares does not take ENOSYS as an error
            errno = ENOSYS;
            return -1;
    }
}

int QoreCaresSockets::aconnect(ares_socket_t sock, const struct sockaddr* address, ares_socklen_t address_len,
        unsigned int flags, void* user_data) {
#ifdef DEBUG
    {
        // a socketpair socket is connected already; the address is its peer's for c-ares
        QoreCaresSockets* self = static_cast<QoreCaresSockets*>(user_data);
        std::lock_guard<std::mutex> lg(self->lock);
        auto it = self->dbg_local_addrs.find(sock);
        if (it != self->dbg_local_addrs.end()) {
            if (address_len > sizeof(struct sockaddr_storage)) {
                errno = EINVAL;
                return -1;
            }
            memcpy(&it->second.first, address, address_len);
            it->second.second = address_len;
            return 0;
        }
    }
#endif
#ifdef __APPLE__
    // TCP Fast Open (see asetsockopt()): the connection is made with the first data that c-ares sends
    if (flags & ARES_SOCKET_CONN_TCP_FASTOPEN) {
        sa_endpoints_t endpoints = {};
        endpoints.sae_dstaddr = address;
        endpoints.sae_dstaddrlen = address_len;
        return connectx(sock, &endpoints, SAE_ASSOCID_ANY, CONNECT_DATA_IDEMPOTENT | CONNECT_RESUME_ON_READ_WRITE,
            nullptr, 0, nullptr, nullptr);
    }
#endif
    return ::connect(sock, address, address_len);
}

ares_ssize_t QoreCaresSockets::arecvfrom(ares_socket_t sock, void* buffer, size_t length, int flags,
        struct sockaddr* address, ares_socklen_t* address_len, void* user_data) {
#ifdef DEBUG
    struct sockaddr_storage peer;
    socklen_t peer_len;
    if (static_cast<QoreCaresSockets*>(user_data)->getDbgLocalAddr(sock, peer, peer_len)) {
        ares_ssize_t rc = ::recv(sock, buffer, length, flags);
        if (rc >= 0 && address && address_len) {
            memcpy(address, &peer, std::min<size_t>(peer_len, *address_len));
            *address_len = peer_len;
        }
        return rc;
    }
#endif
    return ::recvfrom(sock, buffer, length, flags, address, address_len);
}

ares_ssize_t QoreCaresSockets::asendto(ares_socket_t sock, const void* buffer, size_t length, int flags,
        const struct sockaddr* address, ares_socklen_t address_len, void* user_data) {
#ifdef DEBUG
    struct sockaddr_storage peer;
    socklen_t peer_len;
    if (static_cast<QoreCaresSockets*>(user_data)->getDbgLocalAddr(sock, peer, peer_len)) {
        // the socket is connected to its peer
        return ::send(sock, buffer, length, flags);
    }
#endif
    if (address) {
        return ::sendto(sock, buffer, length, flags, address, address_len);
    }
#ifdef DEBUG
    {
        // a send on a TCP socket that is not writable: its connection is still being made
        int type = 0;
        socklen_t tlen = sizeof(type);
        if (!getsockopt(sock, SOL_SOCKET, SO_TYPE, &type, &tlen) && type == SOCK_STREAM) {
            struct pollfd p = {sock, POLLOUT, 0};
            if (::poll(&p, 1, 0) == 0) {
                ++qore_dbg_cares_unconnected_sends;
            }
        }
    }
#endif
    return ::send(sock, buffer, length, flags);
}

int QoreCaresSockets::agetsockname(ares_socket_t sock, struct sockaddr* address, ares_socklen_t* address_len,
        void* user_data) {
#ifdef DEBUG
    struct sockaddr_storage peer;
    socklen_t peer_len;
    if (static_cast<QoreCaresSockets*>(user_data)->getDbgLocalAddr(sock, peer, peer_len)) {
        // the loopback address of the peer's family, with no port
        struct sockaddr_storage self = {};
        socklen_t self_len;
        if (peer.ss_family == AF_INET6) {
            struct sockaddr_in6* a6 = reinterpret_cast<struct sockaddr_in6*>(&self);
            a6->sin6_family = AF_INET6;
            a6->sin6_addr = in6addr_loopback;
            self_len = sizeof(struct sockaddr_in6);
        } else {
            struct sockaddr_in* a4 = reinterpret_cast<struct sockaddr_in*>(&self);
            a4->sin_family = AF_INET;
            a4->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            self_len = sizeof(struct sockaddr_in);
        }
        if (!address || !address_len) {
            errno = EINVAL;
            return -1;
        }
        memcpy(address, &self, std::min<size_t>(self_len, *address_len));
        *address_len = self_len;
        return 0;
    }
#endif
    return ::getsockname(sock, address, address_len);
}

int QoreCaresSockets::abind(ares_socket_t sock, unsigned int flags, const struct sockaddr* address,
        socklen_t address_len, void* user_data) {
#ifdef DEBUG
    struct sockaddr_storage peer;
    socklen_t peer_len;
    if (static_cast<QoreCaresSockets*>(user_data)->getDbgLocalAddr(sock, peer, peer_len)) {
        // a socketpair socket has no address of its own to bind
        return 0;
    }
#endif
    return ::bind(sock, address, address_len);
}

#ifdef DEBUG
bool QoreCaresSockets::getDbgLocalAddr(int sock, struct sockaddr_storage& addr, socklen_t& len) {
    std::lock_guard<std::mutex> lg(lock);
    auto it = dbg_local_addrs.find(sock);
    if (it == dbg_local_addrs.end()) {
        return false;
    }
    addr = it->second.first;
    len = it->second.second;
    return true;
}

void QoreCaresSockets::dbgForgetLocal(int sock) {
    std::lock_guard<std::mutex> lg(lock);
    dbg_local_addrs.erase(sock);
}
#endif

unsigned int QoreCaresSockets::aif_nametoindex(const char* ifname, void* user_data) {
    return if_nametoindex(ifname);
}

const char* QoreCaresSockets::aif_indextoname(unsigned int ifindex, char* ifname_buf, size_t ifname_buf_len,
        void* user_data) {
    if (ifname_buf_len < IF_NAMESIZE) {
        return nullptr;
    }
    return if_indextoname(ifindex, ifname_buf);
}
#endif
#endif

//! Returns true if an unfinished lookup on the channel can never complete, because c-ares lost its query
/** c-ares keeps every query it has sent on its timeout list until the query is answered or ended, so an unfinished
    lookup whose channel has active queries but no timeout has lost a query: nothing will ever send it again, answer
    it, or end it, and the lookup would wait forever.

    c-ares 1.34.7 and 1.34.8 lose a query when a completion callback started from ares_flush_requeue() starts a new
    query - ares_getaddrinfo() moving on to the next search domain, for example - and the new query is given the id
    of the query that completed: ares_flush_requeue() detaches the completed query before its callback, freeing the
    id, and ares_free_query() detaches it a second time afterwards, which removes the new query's id mapping.  The
    answer to the new query is then dropped as unknown, and its retry is discarded when it times out.  c-ares 1.34.9,
    the minimum version (cmake/third-party-sources.cmake; an older system library is not used), releases only the id
    that a query still holds; the check stays as a safety net for a defect that c-ares could have again.

    @param channel the channel of an unfinished lookup, after its events were processed
*/
static bool qore_cares_channel_lost_query(ares_channel_t* channel) {
    struct timeval tv;
    return !ares_timeout(channel, nullptr, &tv) && ares_queue_active_queries(channel) > 0;
}

//! Claims a simulated loss while the lookup is still pending, before c-ares can complete it (#7449).
static inline bool qore_cares_inject_query_loss() {
#ifdef DEBUG
    // a lookup made to lose its query by dbg_cares_lose_query()
    for (int n = qore_dbg_cares_lost_query_count.load(); n > 0;) {
        if (qore_dbg_cares_lost_query_count.compare_exchange_weak(n, n - 1)) {
            return true;
        }
    }
#endif
    return false;
}

//! Processes the sockets that a channel watches, and then its timeouts, once
/** Each call of ares_process_fd() processes the timeouts of the whole channel after its socket: with a call for each
    socket, a query whose answer waits in a socket processed later was ended as timed out when the lookup was delayed
    past its deadline, as when the process ran late under load (qore#7915).  ares_process_fds() reads every socket
    before it processes the timeouts.

    @param channel the channel
    @param fds the sockets that the channel watches, with the events it watches them for (SOCK_POLLIN,
        SOCK_POLLOUT); with none, only the timeouts are processed
*/
static void qore_cares_process_fds(ares_channel_t* channel, const std::vector<std::pair<int, int>>& fds) {
#if ARES_VERSION >= 0x012200
    // c-ares is given the events of the sockets that are ready: c-ares takes a socket that it is given to write as
    // connected (process_write()), and a TCP connection still being made would be written to (qore#7918)
    std::vector<struct pollfd> pfds;
    pfds.reserve(fds.size());
    for (auto& [fd, ev] : fds) {
        pfds.push_back({fd, static_cast<short>(((ev & SOCK_POLLIN) ? POLLIN : 0) | ((ev & SOCK_POLLOUT) ? POLLOUT : 0)),
            0});
    }
    if (!pfds.empty()) {
        int rc;
        int tries = 0;
        while ((rc = ::poll(pfds.data(), pfds.size(), 0)) < 0 && errno == EINTR && ++tries < 10) {
        }
        if (rc < 0) {
            // the readiness is not known: the sockets watched for reading are read, which a socket with nothing to
            // read or still connecting answers with EAGAIN, so that an answer that waits is not timed out; none is
            // written
            for (struct pollfd& p : pfds) {
                p.revents = p.events & POLLIN;
            }
        }
    }
    std::vector<ares_fd_events_t> events;
    events.reserve(pfds.size());
    for (const struct pollfd& p : pfds) {
        // an error or a hang-up is reported for the events that c-ares watches, so that it finds the error
        bool failed = p.revents & (POLLERR | POLLHUP | POLLNVAL);
        unsigned int flags = (((p.events & POLLIN) && (failed || (p.revents & POLLIN))) ? ARES_FD_EVENT_READ : 0)
            | (((p.events & POLLOUT) && (failed || (p.revents & POLLOUT))) ? ARES_FD_EVENT_WRITE : 0);
        if (flags) {
            events.push_back({static_cast<ares_socket_t>(p.fd), flags});
        }
    }
    ares_process_fds(channel, events.empty() ? nullptr : events.data(), events.size(), ARES_PROCESS_FLAG_NONE);
#else
    // c-ares before 1.34 has no ares_process_fds(); the build takes c-ares 1.34.9 or later (see
    // cmake/third-party-sources.cmake)
    if (fds.empty()) {
        ares_process_fd(channel, ARES_SOCKET_BAD, ARES_SOCKET_BAD);
        return;
    }
    for (auto& [fd, ev] : fds) {
        ares_process_fd(channel, (ev & SOCK_POLLIN) ? fd : ARES_SOCKET_BAD, (ev & SOCK_POLLOUT) ? fd : ARES_SOCKET_BAD);
    }
#endif
}

//! Processes one poll and restarts an unfinished lookup whose query was lost.
/** A debug loss takes precedence over a ready answer or an expired timer. A real loss is detected
    after events are processed. Each restart replaces the channel and can also complete the lookup.
*/
template <typename Process, typename Restart>
static int qore_cares_poll_query(ares_channel_t* const& channel, const bool& done, ExceptionSink* xsink,
        Process process, Restart restart) {
    bool lost = qore_cares_inject_query_loss();
    if (!lost) {
        process();
        if (*xsink) {
            return -1;
        }
    }
    while (!done && (lost || qore_cares_channel_lost_query(channel))) {
        if (restart()) {
            return -1;
        }
        lost = !done && qore_cares_inject_query_loss();
    }
    return done ? 0 : 1;
}

QoreCaresAddrInfoResolver::QoreCaresAddrInfoResolver(std::string host, std::string service, int family, int type,
        int protocol, int flags)
        : host(std::move(host)), service(std::move(service)), has_host(true), has_service(true), family(family),
        type(type), protocol(protocol), flags(flags) {
}

QoreCaresAddrInfoResolver::QoreCaresAddrInfoResolver(const char* host, const char* service, int family, int type,
        int protocol, int flags)
        : host(host ? host : ""), service(service ? service : ""), has_host(host), has_service(service),
        family(family), type(type), protocol(protocol), flags(flags) {
    if (!host && (flags & AI_PASSIVE)) {
        this->host = family == AF_INET6 ? "::" : "0.0.0.0";
        has_host = true;
    }
}

QoreCaresAddrInfoResolver::~QoreCaresAddrInfoResolver() {
    if (channel) {
        // ends the lookups and queries of the lookup and of its check with ARES_EDESTRUCTION; their callbacks record
        // nothing that needs the channel
        ares_destroy(channel);
        channel = nullptr;
    }
    if (result) {
        ares_freeaddrinfo(result);
        result = nullptr;
    }
}

void QoreCaresAddrInfoResolver::resetCheck() noexcept {
    pending_check = Check::None;
    running_check = Check::None;
    check_remaining = 0;
    check_found = false;
    lookup_definite = false;
    check_finished = false;
    repeat_failure = ARES_SUCCESS;
    server_failures = 0;
    check_failures_start = 0;
    repeated = false;
}

bool QoreCaresAddrInfoResolver::singleLabel() const {
    return has_host && !host.empty() && host.find('.') == std::string::npos;
}

int QoreCaresAddrInfoResolver::continuePoll(ExceptionSink* xsink) {
    if (!started && start(xsink)) {
        return -1;
    }
    if (done) {
        return status == ARES_SUCCESS ? 0 : -1;
    }

    int rc = qore_cares_poll_query(channel, done, xsink, [&] { process(xsink); }, [&] { return restart(xsink); });
    return rc == 0 && status != ARES_SUCCESS ? -1 : rc;
}

int QoreCaresAddrInfoResolver::restart(ExceptionSink* xsink) {
    if (++lost_query_restarts > QORE_CARES_MAX_LOST_QUERY_RESTARTS) {
        done = true;
        xsink->raiseException("QOREADDRINFO-GETINFO-ERROR", "ares_getaddrinfo(node: '%s', service: '%s', "
            "address_family: %d='%s') error: the resolver lost the lookup's query %u times",
            has_host ? host.c_str() : "", has_service ? service.c_str() : "", family, q_af_to_str(family),
            QORE_CARES_MAX_LOST_QUERY_RESTARTS);
        return -1;
    }
    // ares_destroy() ends the lost query with ARES_EDESTRUCTION, which is not the lookup's result
    restarting = true;
    ares_destroy(channel);
    restarting = false;
    channel = nullptr;
    // the destroyed channel's sockets are closed; the new channel reports its own
    fd_events.clear();
    // the lookup starts again on a new channel: a check of its failure that was started (see complete()) is dropped
    resetCheck();
    started = false;
    status = ARES_SUCCESS;
    return start(xsink);
}

void QoreCaresAddrInfoResolver::getExtraFds(std::vector<std::pair<int, int>>& fds) const {
    if (!channel || done) {
        return;
    }

    for (auto& [fd, events] : fd_events) {
        fds.push_back({fd, events});
    }
}

int QoreCaresAddrInfoResolver::getPollTimeoutMs() const {
    if (!channel || done) {
        return -1;
    }

    struct timeval tv;
    struct timeval* tvp = ares_timeout(channel, nullptr, &tv);
    if (!tvp) {
        return -1;
    }
    int64_t ms = static_cast<int64_t>(tvp->tv_sec) * 1000 + (tvp->tv_usec + 999) / 1000;
    return ms <= 0 ? 1 : static_cast<int>(std::min<int64_t>(ms, INT_MAX));
}

bool QoreCaresAddrInfoResolver::startNumeric() {
    // other flags change the answer (a canonical name, a wildcard address, address configuration checks): c-ares
    // resolves those
    if (!has_host || (flags & ~(AI_NUMERICHOST | AI_NUMERICSERV))) {
        return false;
    }

    // a numeric port, or none; a service name needs the services database
    unsigned port = 0;
    if (has_service) {
        if (service.empty() || service.size() > 5 || service.find_first_not_of("0123456789") != std::string::npos) {
            return false;
        }
        port = static_cast<unsigned>(strtoul(service.c_str(), nullptr, 10));
        if (port > 65535) {
            return false;
        }
    }

    SocketResolvedAddrInfo ai;
    ai.socktype = type;
    ai.protocol = protocol;
    struct sockaddr_in* in4 = reinterpret_cast<struct sockaddr_in*>(&ai.addr);
    struct sockaddr_in6* in6 = reinterpret_cast<struct sockaddr_in6*>(&ai.addr);

    // the same tests as ares_getaddrinfo() makes (ares_getaddrinfo.c, ares_addrinfo_numeric()), including its
    // handling of the family hint: an IPv4 address is also given for an IPv6 hint, and an IPv6 address is not given
    // for an IPv4 hint
    bool is_v4 = false;
    if (family == AF_INET || family == AF_INET6 || family == AF_UNSPEC) {
        // it only looks like an IPv4 address if it is all digits and dots, with three dots
        size_t numdots = 0;
        bool valid = true;
        for (char c : host) {
            if (c == '.') {
                ++numdots;
            } else if (c < '0' || c > '9') {
                valid = false;
                break;
            }
        }
        is_v4 = valid && numdots == 3 && ares_inet_pton(AF_INET, host.c_str(), &in4->sin_addr) == 1;
    }
    if (is_v4) {
        in4->sin_family = AF_INET;
        in4->sin_port = htons(static_cast<uint16_t>(port));
        ai.family = AF_INET;
        ai.addrlen = sizeof(struct sockaddr_in);
    } else if ((family == AF_INET6 || family == AF_UNSPEC)
            && ares_inet_pton(AF_INET6, host.c_str(), &in6->sin6_addr) == 1) {
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons(static_cast<uint16_t>(port));
        ai.family = AF_INET6;
        ai.addrlen = sizeof(struct sockaddr_in6);
    } else {
        // not an address, or an IPv6 address for an IPv4 hint: c-ares answers (or fails)
        return false;
    }
    addrs.push_back(ai);
    status = ARES_SUCCESS;
    started = done = true;
    return true;
}

int QoreCaresAddrInfoResolver::start(ExceptionSink* xsink) {
    // c-ares defines ARES_AI_NUMERICHOST but does not enforce it in ares_getaddrinfo(). Do not let a
    // numeric-only request fall through to /etc/hosts or DNS, including a resolvable name such as localhost.
    if (has_host && (flags & AI_NUMERICHOST)) {
        struct in6_addr addr;
        if (ares_inet_pton(AF_INET, host.c_str(), &addr) != 1
                && ares_inet_pton(AF_INET6, host.c_str(), &addr) != 1) {
            started = done = true;
            status = ARES_ENONAME;
            return raiseError(xsink);
        }
    }
    // an address literal needs no lookup
    if (startNumeric()) {
        return 0;
    }
    if (qore_cares_library_init(xsink)) {
        return -1;
    }

    struct ares_options options = {};
    options.sock_state_cb = sockStateCallback;
    options.sock_state_cb_data = this;
    int optmask = ARES_OPT_SOCK_STATE_CB;
    QoreCaresDebugOptionStorage debug_storage;
    std::string debug_servers = qore_cares_debug_servers(options, optmask, debug_storage);
    std::string debug_hosts_file = qore_cares_debug_hosts_file();
    if (!debug_hosts_file.empty()) {
        options.hosts_path = &debug_hosts_file[0];
        optmask |= ARES_OPT_HOSTS_FILE;
    }

    // c-ares answers a localhost name with the addresses of the hosts file and adds the loopback address of each
    // address family that the file does not give it (RFC 6761 section 6.3), and it merges the hosts file entries
    // that share an address or a name, so a name listed only at 127.0.0.1 gets the ::1 of localhost when localhost is
    // also listed at 127.0.0.1 (qore#6642); the system resolver answers a name that the hosts file lists with the
    // file's addresses for it only, and those are kept (see keepHostsFileAddresses())
    hosts_file_addrs.clear();
    hosts_file_localhost = has_host && qore_is_localhost_name(host);
    if (has_host) {
        std::string hosts_file = qore_cares_hosts_file(debug_hosts_file);
        if (!hosts_file.empty()) {
            qore_hosts_file_addresses(hosts_file, host, hosts_file_addrs);
        }
    }

    int rc = qore_cares_init_channel(&channel, &options, optmask);
    if (rc != ARES_SUCCESS) {
        xsink->raiseException("QOREADDRINFO-GETINFO-ERROR", "ares_init_options() failed: %s",
            ares_strerror(rc));
        return -1;
    }
#if ARES_VERSION >= 0x012200
    // the channel's sockets stay open while an async I/O thread has them registered
    qore_cares_debug_transport(sockets, debug_storage);
    rc = sockets.install(channel);
    if (rc != ARES_SUCCESS) {
        xsink->raiseException("QOREADDRINFO-GETINFO-ERROR", "ares_set_socket_functions_ex() failed: %s",
            ares_strerror(rc));
        return -1;
    }
#endif
    rc = qore_cares_set_debug_servers(channel, debug_servers);
    if (rc != ARES_SUCCESS) {
        xsink->raiseException("QOREADDRINFO-GETINFO-ERROR", "ares_set_servers_ports_csv() failed: %s",
            ares_strerror(rc));
        return -1;
    }
    // the queries that fail are counted, so that only a definite failure of a lookup during which one failed is
    // checked (see complete())
    ares_set_server_state_callback(channel, serverStateCallback, this);

    hints = {};
    // POSIX AI_* and c-ares ARES_AI_* flags have different values, including across operating systems.
    // Translate their meanings rather than passing the platform bitmask to c-ares unchanged.
    static constexpr std::pair<int, int> flag_map[] = {
        {AI_PASSIVE, ARES_AI_PASSIVE},
        {AI_CANONNAME, ARES_AI_CANONNAME},
        {AI_NUMERICHOST, ARES_AI_NUMERICHOST},
        {AI_NUMERICSERV, ARES_AI_NUMERICSERV},
#ifdef AI_V4MAPPED
        {AI_V4MAPPED, ARES_AI_V4MAPPED},
#endif
#ifdef AI_ALL
        {AI_ALL, ARES_AI_ALL},
#endif
#ifdef AI_ADDRCONFIG
        {AI_ADDRCONFIG, ARES_AI_ADDRCONFIG},
#endif
    };
    for (const auto& [native_flag, cares_flag] : flag_map) {
        if (flags & native_flag) {
            hints.ai_flags |= cares_flag;
        }
    }
    if (has_service && !service.empty() && service.find_first_not_of("0123456789") == std::string::npos) {
        // Numeric ports, including ephemeral port zero, never need a potentially blocking NSS lookup.
        hints.ai_flags |= ARES_AI_NUMERICSERV;
    }
    hints.ai_family = family;
    hints.ai_socktype = type;
    hints.ai_protocol = protocol;

    started = true;
    {
        // c-ares reads the HOSTALIASES environment variable when it starts the lookup of a name without a dot
        // (ares_lookup_hostaliases()) and uses the string that getenv() returns, so the environment must not change
        // meanwhile; fork() does not wait for this hold (see qore_cares_init_channel()), and the completion callback,
        // which can run here, only records the result
        QoreEnvironmentReadLock env_lock;
#ifdef DEBUG
        qore_dbg_cares_lookup_env_read();
#endif
        ares_getaddrinfo(channel, has_host ? host.c_str() : nullptr, has_service ? service.c_str() : nullptr,
            &hints, callback, this);
    }
    advance();
    if (done) {
        return status == ARES_SUCCESS ? 0 : raiseError(xsink);
    }
    return 0;
}

void QoreCaresAddrInfoResolver::advance() {
    while (!done) {
        if (lookup_definite) {
            lookup_definite = false;
            // a query of the lookup failed, and c-ares can have hidden its failure behind the definite status (see
            // complete()); a definite failure of a lookup during which no query failed is not checked: a check sends
            // again a query whose answer the query cache of the channel does not keep, such as an NXDOMAIN answer
            // without an SOA record (c-ares keeps an answer without records for its maximum TTL)
            // the failures of this lookup: those since the check that started it again, if it was
            bool failed = server_failures > check_failures_start;
            if (failed && family == AF_UNSPEC) {
                pending_check = Check::Confirm;
            } else if (failed && singleLabel()) {
                pending_check = Check::Probe;
            } else {
                done = true;
                break;
            }
        } else if (check_finished) {
            check_finished = false;
            finishCheck();
            if (done) {
                break;
            }
        }
        if (pending_check == Check::None) {
            break;
        }
        // a check can end at once, for example with answers from the query cache
        startCheck();
    }
}

void QoreCaresAddrInfoResolver::startCheck() {
    Check check = pending_check;
    pending_check = Check::None;
    running_check = check;
    check_found = false;
    check_failures_start = server_failures;
    switch (check) {
        case Check::Confirm:
            startConfirmation();
            break;
        case Check::Probe:
            startProbe();
            break;
        case Check::Repeat:
            startRepeat();
            break;
        case Check::None:
            break;
    }
}

void QoreCaresAddrInfoResolver::startConfirmation() {
    assert(family == AF_UNSPEC);
    check_remaining = 2;
    // the status reported if the answers of both families are definite
    check_status = status;
    struct ares_addrinfo_hints family_hints = hints;
    QoreEnvironmentReadLock env_lock;
#ifdef DEBUG
    qore_dbg_cares_lookup_env_read();
#endif
    // a callback can run here, before the second lookup has started; it only records its result
    family_hints.ai_family = AF_INET6;
    ares_getaddrinfo(channel, has_host ? host.c_str() : nullptr, has_service ? service.c_str() : nullptr,
        &family_hints, confirmCallback, this);
    family_hints.ai_family = AF_INET;
    ares_getaddrinfo(channel, has_host ? host.c_str() : nullptr, has_service ? service.c_str() : nullptr,
        &family_hints, confirmCallback, this);
}

void QoreCaresAddrInfoResolver::startProbe() {
    assert(singleLabel());
    // the record types that the lookup asked for: c-ares 1.34.9 asks for AAAA records only for an IPv6 lookup, also
    // with AI_V4MAPPED, so an A record of the name would hide a failure for AAAA
    std::vector<ares_dns_rec_type_t> types;
    if (family != AF_INET6) {
        types.push_back(ARES_REC_TYPE_A);
    }
    if (family != AF_INET) {
        types.push_back(ARES_REC_TYPE_AAAA);
    }
    check_remaining = static_cast<int>(types.size());
    check_status = status;
    // a query names the host itself, without the search domains; c-ares looks up a single-label name with the name
    // that HOSTALIASES gives it, if any (ares_lookup_hostaliases()), and the query names the host as given: the
    // SERVFAIL or REFUSED answer that c-ares hid is one for a name that the DNS server was asked for, which an alias
    // is not, so a host with an alias is asked for as given, and its answer only tells whether that name fails
    for (ares_dns_rec_type_t type : types) {
        ares_query_dnsrec(channel, host.c_str(), ARES_CLASS_IN, type, probeCallback, this, nullptr);
    }
}

void QoreCaresAddrInfoResolver::startRepeat() {
    repeated = true;
    addrs.clear();
    QoreEnvironmentReadLock env_lock;
#ifdef DEBUG
    qore_dbg_cares_lookup_env_read();
#endif
    ares_getaddrinfo(channel, has_host ? host.c_str() : nullptr, has_service ? service.c_str() : nullptr,
        &hints, callback, this);
}

void QoreCaresAddrInfoResolver::process(ExceptionSink* xsink) {
    std::vector<std::pair<int, int>> fds;
    getExtraFds(fds);
    qore_cares_process_fds(channel, fds);
    advance();
    if (done && status != ARES_SUCCESS) {
        raiseError(xsink);
    }
}

void QoreCaresAddrInfoResolver::callback(void* arg, int status, int, struct ares_addrinfo* res) {
    reinterpret_cast<QoreCaresAddrInfoResolver*>(arg)->complete(status, res);
}

void QoreCaresAddrInfoResolver::confirmCallback(void* arg, int status, int, struct ares_addrinfo* res) {
    // only the status and whether the family has an address are used: an address makes the lookup start again
    bool found = status == ARES_SUCCESS && res && res->nodes;
    if (res) {
        ares_freeaddrinfo(res);
    }
    reinterpret_cast<QoreCaresAddrInfoResolver*>(arg)->checked(status, found);
}

void QoreCaresAddrInfoResolver::probeCallback(void* arg, ares_status_t status, size_t,
        const ares_dns_record_t* dnsrec) {
    // ARES_SUCCESS is an answer with records (ares_dns_query_reply_tostatus()), which can be a CNAME record alone:
    // only a record of the type asked for is an address
    bool found = false;
    if (status == ARES_SUCCESS && dnsrec && ares_dns_record_query_cnt(dnsrec) > 0) {
        ares_dns_rec_type_t qtype;
        if (ares_dns_record_query_get(dnsrec, 0, nullptr, &qtype, nullptr) == ARES_SUCCESS) {
            size_t n = ares_dns_record_rr_cnt(dnsrec, ARES_SECTION_ANSWER);
            for (size_t i = 0; i < n && !found; ++i) {
                const ares_dns_rr_t* rr = ares_dns_record_rr_get_const(dnsrec, ARES_SECTION_ANSWER, i);
                found = rr && ares_dns_rr_get_type(rr) == qtype;
            }
        }
    }
    reinterpret_cast<QoreCaresAddrInfoResolver*>(arg)->checked(found || status != ARES_SUCCESS ? status
        : ARES_ENODATA, found);
}

void QoreCaresAddrInfoResolver::serverStateCallback(const char*, ares_bool_t success, int, void* data) {
    if (!success) {
        ++reinterpret_cast<QoreCaresAddrInfoResolver*>(data)->server_failures;
    }
}

void QoreCaresAddrInfoResolver::sockStateCallback(void* arg, ares_socket_t socket_fd, int readable, int writable) {
    reinterpret_cast<QoreCaresAddrInfoResolver*>(arg)->updateFd(socket_fd, readable, writable);
}

void QoreCaresAddrInfoResolver::updateFd(ares_socket_t socket_fd, int readable, int writable) {
    int events = 0;
    if (readable) {
        events |= SOCK_POLLIN;
    }
    if (writable) {
        events |= SOCK_POLLOUT;
    }
    int fd = static_cast<int>(socket_fd);
    if (events) {
        fd_events[fd] = events;
    } else {
        fd_events.erase(fd);
    }
}

void QoreCaresAddrInfoResolver::complete(int new_status, struct ares_addrinfo* res) {
    if (restarting) {
        if (res) {
            ares_freeaddrinfo(res);
        }
        return;
    }
    status = new_status;
    if (result) {
        // the result of the lookup before it was started again (see startRepeat())
        ares_freeaddrinfo(result);
    }
    result = res;
    if (status == ARES_SUCCESS && result) {
        addAddresses(result);
        keepHostsFileAddresses();
        if (addrs.empty()) {
            status = ARES_ENODATA;
        }
    } else if (qore_cares_status_is_definite(status)) {
        if (repeated && repeat_failure != ARES_SUCCESS) {
            // the lookup started again failed with a definite status, but the check before it saw a failure that
            // might not happen again: the answers of the server changed, and a failure is never reported as definite
            // after a check saw a temporary failure
            status = repeat_failure;
        } else {
            // whether the failure is checked is decided after c-ares has returned (see advance()): c-ares 1.34.9
            // reports the failed queries (serverStateCallback()) when its public call returns, after the lookup's
            // callback; a lookup started again is checked like the first one, as its own queries can fail
            lookup_definite = true;
            return;
        }
    }
    done = true;
}

void QoreCaresAddrInfoResolver::checked(int new_status, bool found) {
    if (restarting) {
        return;
    }
    assert(check_remaining > 0);
    if (found) {
        check_found = true;
    } else if (new_status != ARES_SUCCESS && !qore_cares_status_is_definite(new_status)
            && qore_cares_status_is_definite(check_status)) {
        // an answer that is not definite makes the failure one that might not happen again
        check_status = new_status;
    }
    if (!--check_remaining) {
        // ended after c-ares has returned (see advance())
        check_finished = true;
    }
}

void QoreCaresAddrInfoResolver::finishCheck() {
    if (check_found) {
        if (repeated) {
            // the check of the lookup started again found an address again, but the lookup failed: the answers of the
            // server keep changing, and a query failed, so the failure is not definite; the status of the check if it
            // saw a temporary one, otherwise ESERVFAIL, as c-ares does not say how the query failed
            status = qore_cares_status_is_definite(check_status) ? ARES_ESERVFAIL : check_status;
            done = true;
            return;
        }
        // the name has an address after all: the lookup is started again once, and its result is the answer, in
        // the order that c-ares gives it (RFC 6724); a temporary failure that the check saw is reported if the
        // lookup started again fails with a definite status (see complete()), and a definite failure of the lookup
        // started again during which a query failed is checked again
        repeat_failure = qore_cares_status_is_definite(check_status) ? ARES_SUCCESS : check_status;
        pending_check = Check::Repeat;
        return;
    }
    status = check_status;
    // the lookups of a confirmation are of a single-label name with the search domains too: a SERVFAIL or REFUSED
    // answer for the name itself is hidden again, and the name is asked for if a query failed meanwhile
    if (running_check == Check::Confirm && qore_cares_status_is_definite(status) && singleLabel()
            && server_failures > check_failures_start) {
        pending_check = Check::Probe;
        return;
    }
    done = true;
}

void QoreCaresAddrInfoResolver::addAddresses(const struct ares_addrinfo* res) {
    bool first = addrs.empty();
    const char* canonname = nullptr;
    if (flags & AI_CANONNAME) {
        canonname = res->name && *res->name
            ? res->name
            : (res->cnames && res->cnames->name && *res->cnames->name ? res->cnames->name : nullptr);
    }
    for (struct ares_addrinfo_node* n = res->nodes; n; n = n->ai_next) {
        if (!n->ai_addr || n->ai_addrlen <= 0
                || n->ai_addrlen > static_cast<ares_socklen_t>(sizeof(struct sockaddr_storage))) {
            continue;
        }
        SocketResolvedAddrInfo ai;
        ai.family = n->ai_family;
        ai.socktype = n->ai_socktype;
        ai.protocol = n->ai_protocol;
        ai.addrlen = static_cast<socklen_t>(n->ai_addrlen);
        memcpy(&ai.addr, n->ai_addr, n->ai_addrlen);
        if (first && canonname) {
            ai.canonname = canonname;
        }
        addrs.push_back(ai);
        first = false;
    }
}

void QoreCaresAddrInfoResolver::keepHostsFileAddresses() noexcept {
    if (hosts_file_addrs.empty() || addrs.empty()) {
        return;
    }
    // for a localhost name, the loopback address of an address family that the hosts file does not give the name is
    // the only answer of a lookup in that family (RFC 6761 section 6.3), and is kept; another name that the file lists
    // gets the file's addresses only, also when that leaves none in the family looked up (qore#6642)
    if (hosts_file_localhost && std::none_of(addrs.begin(), addrs.end(), [this] (const SocketResolvedAddrInfo& ai) {
                return qore_hosts_file_has_address(hosts_file_addrs, ai);
            })) {
        return;
    }
    // the canonical name belongs to the first address
    std::string canonname = std::move(addrs.front().canonname);
    addrs.erase(std::remove_if(addrs.begin(), addrs.end(), [this] (const SocketResolvedAddrInfo& ai) {
        return !qore_hosts_file_has_address(hosts_file_addrs, ai);
    }), addrs.end());
    if (!addrs.empty()) {
        addrs.front().canonname = std::move(canonname);
    }
}

const char* qore_cares_status_name(int status) {
    switch (status) {
        case ARES_ENODATA: return "ENODATA";
        case ARES_EFORMERR: return "EFORMERR";
        case ARES_ESERVFAIL: return "ESERVFAIL";
        case ARES_ENOTFOUND: return "ENOTFOUND";
        case ARES_ENOTIMP: return "ENOTIMP";
        case ARES_EREFUSED: return "EREFUSED";
        case ARES_EBADQUERY: return "EBADQUERY";
        case ARES_EBADNAME: return "EBADNAME";
        case ARES_EBADFAMILY: return "EBADFAMILY";
        case ARES_EBADRESP: return "EBADRESP";
        case ARES_ECONNREFUSED: return "ECONNREFUSED";
        case ARES_ETIMEOUT: return "ETIMEOUT";
        case ARES_EOF: return "EOF";
        case ARES_EFILE: return "EFILE";
        case ARES_ENOMEM: return "ENOMEM";
        case ARES_EDESTRUCTION: return "EDESTRUCTION";
        case ARES_EBADSTR: return "EBADSTR";
        case ARES_EBADFLAGS: return "EBADFLAGS";
        case ARES_ENONAME: return "ENONAME";
        case ARES_EBADHINTS: return "EBADHINTS";
        case ARES_ENOTINITIALIZED: return "ENOTINITIALIZED";
        case ARES_ECANCELLED: return "ECANCELLED";
        case ARES_ESERVICE: return "ESERVICE";
        case ARES_ENOSERVER: return "ENOSERVER";
        default: return "EUNKNOWN";
    }
}

bool qore_cares_status_is_definite(int status) {
    return status == ARES_ENOTFOUND || status == ARES_ENODATA;
}

QoreHashNode* qore_cares_error_arg(int status) {
    QoreHashNode* h = new QoreHashNode(autoTypeInfo);
    h->setKeyValue("status", new QoreStringNode(qore_cares_status_name(status)), nullptr);
    return h;
}

int QoreCaresAddrInfoResolver::raiseError(ExceptionSink* xsink) const {
    // the argument gives the resolver's status, which tells a definite answer (such as ENOTFOUND: the name does not
    // exist) from a failure that might not happen again (such as ETIMEOUT or ESERVFAIL)
    xsink->raiseExceptionArg("QOREADDRINFO-GETINFO-ERROR", qore_cares_error_arg(status),
        "ares_getaddrinfo(node: '%s', service: '%s', address_family: %d='%s') error: %s",
        has_host ? host.c_str() : "", has_service ? service.c_str() : "", family, q_af_to_str(family),
        ares_strerror(status));
    return -1;
}

static QoreListNode* qore_socket_resolved_addrinfo_to_list(const std::vector<SocketResolvedAddrInfo>& addrs,
        bool has_service) {
    QoreListNode* l = new QoreListNode(autoHashTypeInfo);

    for (const SocketResolvedAddrInfo& ai : addrs) {
        const struct sockaddr* addr = reinterpret_cast<const struct sockaddr*>(&ai.addr);
        QoreHashNode* h = new QoreHashNode(autoTypeInfo);
        qore_hash_private* hh = qore_hash_private::get(*h);

        if (!ai.canonname.empty()) {
            hh->setKeyValueIntern("canonname", new QoreStringNode(ai.canonname));
        }

        QoreStringNode* addr_str = q_addr_to_string2(addr);
        if (addr_str) {
            hh->setKeyValueIntern("address", addr_str);
            hh->setKeyValueIntern("address_desc", QoreAddrInfo::getAddressDesc(ai.family, addr_str->getBuffer()));
        }

        hh->setKeyValueIntern("family", ai.family);
        hh->setKeyValueIntern("familystr", new QoreStringNode(QoreAddrInfo::getFamilyName(ai.family)));
        hh->setKeyValueIntern("socktype", ai.socktype);
        hh->setKeyValueIntern("protocol", ai.protocol);
        hh->setKeyValueIntern("addrlen", static_cast<int64>(ai.addrlen));
        if (has_service) {
            int port = q_get_port_from_addr(addr);
            if (port != -1) {
                hh->setKeyValueIntern("port", port);
            }
        }

        l->push(h, nullptr);
    }

    return l;
}

class QoreSocketControllerResolveAddrInfoPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerResolveAddrInfoPollOperation(const char* node, const char* service, int family,
            int socktype, int protocol, int flags, AbstractAsyncAction* action = nullptr)
            : node(node ? node : ""), service(service ? service : ""), has_node(node), has_service(service),
            family(q_get_af(family)), socktype(q_get_sock_type(socktype)), protocol(protocol), flags(flags),
            action(action) {
    }

    DLLLOCAL virtual ~QoreSocketControllerResolveAddrInfoPollOperation() {
        ExceptionSink xsink;
        cleanupAction(&xsink);
        if (xsink) {
            xsink.clear();
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        done = true;
        resolver.reset();
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        if (!resolver) {
            resolver = std::make_unique<QoreCaresAddrInfoResolver>(
                has_node ? node.c_str() : nullptr,
                has_service ? service.c_str() : nullptr,
                family, socktype, protocol, flags);
        }

        int rc = resolver->continuePoll(xsink);
        if (*xsink || rc < 0) {
            done = true;
            resolver.reset();
            return nullptr;
        }
        if (rc) {
            return getResolverPollInfo(xsink);
        }

        addrs = resolver->getAddresses();
        resolver.reset();
        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return done ? qore_socket_resolved_addrinfo_to_list(addrs, has_service) : QoreValue();
    }

    DLLLOCAL virtual bool handleCompletion(bool canceled, const QoreHashNode* ex_hash,
            ExceptionSink* xsink) override {
        if (!action) {
            return false;
        }

        if (canceled) {
            action->executeError("QOREADDRINFO-CANCELLED", "async address resolution was canceled", xsink);
            cleanupAction(xsink);
            return true;
        }

        if (ex_hash) {
            const char* err = "QOREADDRINFO-GETINFO-ERROR";
            const char* desc = "async address resolution failed";
            // note: these values can be held in inline short string storage, which has no
            // QoreStringNode; the helpers must stay in scope while "err" and "desc" are used below
            QoreStringDataHelper err_v(ex_hash->getKeyValue("err"));
            QoreStringDataHelper desc_v(ex_hash->getKeyValue("desc"));
            if (err_v) {
                err = err_v.c_str();
            }
            if (desc_v) {
                desc = desc_v.c_str();
            }
            // the argument too, as the synchronous call raises it: a name lookup error has the resolver's status in
            // it
            action->executeErrorArg(err, desc, ex_hash->getKeyValue("arg").refSelf(), xsink);
            cleanupAction(xsink);
            return true;
        }

        ValueHolder rv(getOutput(), xsink);
        if (*xsink) {
            action->executeError("QOREADDRINFO-GETINFO-ERROR",
                "async address resolution completed with an exception while retrieving output", xsink);
            cleanupAction(xsink);
            return true;
        }
        if (rv->isNothing()) {
            action->executeError("QOREADDRINFO-GETINFO-ERROR",
                "async address resolution completed without returning address info", xsink);
            cleanupAction(xsink);
            return true;
        }
        if (rv->getType() != NT_LIST) {
            QoreString desc;
            desc.sprintf("expected a list from async address resolution, got '%s'", rv->getFullTypeName());
            action->executeError("QOREADDRINFO-GETINFO-ERROR", desc.c_str(), xsink);
            cleanupAction(xsink);
            return true;
        }
        action->execute(rv.release(), xsink);
        cleanupAction(xsink);
        return true;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        if (done) {
            return "done";
        }
        return resolver ? "resolving-addrinfo" : "starting-addrinfo";
    }

private:
    DLLLOCAL QoreHashNode* getResolverPollInfo(ExceptionSink* xsink) const {
        std::vector<std::pair<int, int>> extra_fds;
        resolver->getExtraFds(extra_fds);
        QoreHashNode* rv = getSocketPollInfoHash(xsink, 0, extra_fds);
        if (*xsink) {
            return nullptr;
        }
        int poll_timeout_ms = resolver->getPollTimeoutMs();
        rv->setKeyValue("poll_timeout_ms", poll_timeout_ms >= 0 ? poll_timeout_ms : 1, xsink);
        return rv;
    }

    DLLLOCAL void cleanupAction(ExceptionSink* xsink) {
        if (action) {
            action->deref(xsink);
            action = nullptr;
        }
    }

    std::string node;
    std::string service;
    bool has_node = false;
    bool has_service = false;
    int family = AF_UNSPEC;
    int socktype = SOCK_STREAM;
    int protocol = 0;
    int flags = 0;
    std::unique_ptr<QoreCaresAddrInfoResolver> resolver;
    std::vector<SocketResolvedAddrInfo> addrs;
    AbstractAsyncAction* action = nullptr;
    bool done = false;
};

QoreListNode* qore_socket_resolve_addrinfo_asyncio(ExceptionSink* xsink, const char* node, const char* service,
        int family, int flags, int socktype, int protocol, int timeout_ms) {
    ReferenceHolder<SocketPollOperationBase> poller_holder(
        new QoreSocketControllerResolveAddrInfoPollOperation(node, service, family, socktype, protocol, flags),
        xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreEventNotifier> notifier_holder(new QoreEventNotifier(xsink), xsink);
    if (*xsink || !notifier_holder->isValid()) {
        return nullptr;
    }
    QoreEventNotifier* notifier_raw = *notifier_holder;
    notifier_raw->ref();
    ReferenceHolder<QoreObject> sock_obj(new QoreObject(QC_EVENTNOTIFIER, getProgram(), notifier_raw), xsink);
    ReferenceHolder<QoreObject> op_obj(new QoreObject(QC_SOCKETPOLLOPERATION, getProgram(), *poller_holder), xsink);
    poller_holder->setSelf(*op_obj);
    SocketPollOperationBase* poller = *poller_holder;
    poller_holder.release();

    if (!*xsink) {
        qore_poll_op_set_member(op_obj, "sock", (*sock_obj)->objectRefSelf(), xsink);
        qore_poll_op_set_member(op_obj, "goal", new QoreStringNode("resolve-addrinfo"), xsink);
    }
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_exec_poll_operation(*sock_obj, *notifier_holder, *op_obj, timeout_ms, "resolveAddrInfo", xsink),
        xsink);
    if (*xsink) {
        return nullptr;
    }

    ValueHolder rv(poller->getOutput(), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (rv->isNothing()) {
        xsink->raiseException("QOREADDRINFO-GETINFO-ERROR",
            "async address resolution completed without returning address info");
        return nullptr;
    }
    if (rv->getType() != NT_LIST) {
        xsink->raiseException("QOREADDRINFO-GETINFO-ERROR",
            "expected a list from async address resolution, got '%s'", rv->getFullTypeName());
        return nullptr;
    }
    return rv.releaseAs<QoreListNode>();
}

QoreFuture* qore_socket_resolve_addrinfo_asyncio_future(ExceptionSink* xsink, const char* node, const char* service,
        int family, int flags, int socktype, int protocol, int timeout_ms) {
    ReferenceHolder<QorePromise> promise(new QorePromise(), xsink);
    ReferenceHolder<QoreFuture> future(promise->getFuture(xsink), xsink);
    if (*xsink || !future) {
        return nullptr;
    }

    ReferenceHolder<AbstractAsyncAction> action(new PromiseAction(*promise, nullptr), xsink);
    ReferenceHolder<SocketPollOperationBase> poller_holder(
        new QoreSocketControllerResolveAddrInfoPollOperation(node, service, family, socktype, protocol, flags,
            action.release()),
        xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreEventNotifier> notifier_holder(new QoreEventNotifier(xsink), xsink);
    if (*xsink || !notifier_holder->isValid()) {
        return nullptr;
    }
    QoreEventNotifier* notifier_raw = *notifier_holder;
    notifier_raw->ref();
    ReferenceHolder<QoreObject> sock_obj(new QoreObject(QC_EVENTNOTIFIER, getProgram(), notifier_raw), xsink);
    ReferenceHolder<QoreObject> op_obj(new QoreObject(QC_SOCKETPOLLOPERATION, getProgram(), *poller_holder), xsink);
    poller_holder->setSelf(*op_obj);
    poller_holder.release();

    if (!*xsink) {
        qore_poll_op_set_member(op_obj, "sock", (*sock_obj)->objectRefSelf(), xsink);
        qore_poll_op_set_member(op_obj, "goal", new QoreStringNode("resolve-addrinfo"), xsink);
    }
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

    const std::string& socket_hash = notifier_holder->getIoIdentityHash();

    std::string owner("QoreDNS::getaddrinfo_async:");
    owner += socket_hash;

    std::string key(owner);
    key += ':';
    key += std::to_string(++qore_socket_sync_exec_seq);

    ReferenceHolder<QoreHashNode> info(new QoreHashNode(hashdeclSocketPollOperationInfo, xsink), xsink);
    // as it is: a socket that another thread deletes counts as closed for the operation (qore#7779)
    qore_hash_private::setKeyValueAsStored(**info, "sock", (*sock_obj)->objectRefSelf(), xsink);
    qore_hash_private::setKeyValueAsStored(**info, "spop", (*op_obj)->objectRefSelf(), xsink);
    info->setKeyValue("owner", new QoreStringNode(owner), xsink);
    info->setKeyValue("key", new QoreStringNode(key), xsink);
    info->setKeyValue("to", timeout_ms, xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreObject> queue_obj(ctrl->submit(*ctl_obj, info.release(), false, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    return future.release();
}

struct SocketResolvedHostByAddrInfo {
    int family = AF_UNSPEC;
    int length = 0;
    int status = ARES_SUCCESS;
    std::string name;
    std::vector<std::string> aliases;
    std::vector<std::string> addresses;
};

static QoreHashNode* qore_socket_resolved_hostbyaddr_to_hash(const SocketResolvedHostByAddrInfo& info) {
    if (info.name.empty()) {
        return nullptr;
    }

    QoreHashNode* h = new QoreHashNode(autoTypeInfo);
    qore_hash_private* hh = qore_hash_private::get(*h);

    hh->setKeyValueIntern("name", new QoreStringNode(info.name));

    QoreListNode* aliases = new QoreListNode(stringTypeInfo);
    for (const std::string& alias : info.aliases) {
        aliases->push(new QoreStringNode(alias), nullptr);
    }
    hh->setKeyValueIntern("aliases", aliases);

    switch (info.family) {
        case AF_INET:
            hh->setKeyValueIntern("typename", new QoreStringNode("ipv4"));
            hh->setKeyValueIntern("type", AF_INET);
            hh->setKeyValueIntern("len", info.length ? info.length : 4);
            break;
        case AF_INET6:
            hh->setKeyValueIntern("typename", new QoreStringNode("ipv6"));
            hh->setKeyValueIntern("type", AF_INET6);
            hh->setKeyValueIntern("len", info.length ? info.length : 16);
            break;
        default:
            hh->setKeyValueIntern("typename", new QoreStringNode("unknown"));
            break;
    }

    QoreListNode* addresses = new QoreListNode(stringTypeInfo);
    for (const std::string& address : info.addresses) {
        addresses->push(new QoreStringNode(address), nullptr);
    }
    hh->setKeyValueIntern("addresses", addresses);

    return h;
}

class QoreCaresHostByAddrResolver {
public:
    DLLLOCAL QoreCaresHostByAddrResolver(const struct sockaddr_storage& addr, socklen_t len)
            : addr(addr), len(len) {
        info.family = addr.ss_family;
    }

    DLLLOCAL ~QoreCaresHostByAddrResolver() {
        if (channel) {
            ares_destroy(channel);
            channel = nullptr;
        }
    }

    DLLLOCAL int continuePoll(ExceptionSink* xsink) {
        if (!started && start(xsink)) {
            return -1;
        }
        if (done) {
            return 0;
        }

        return qore_cares_poll_query(channel, done, xsink, [&] { process(); }, [&] { return restart(xsink); });
    }

    DLLLOCAL void getExtraFds(std::vector<std::pair<int, int>>& fds) const {
        if (!channel || done) {
            return;
        }

        for (auto& [fd, events] : fd_events) {
            fds.push_back({fd, events});
        }
    }

    DLLLOCAL int getPollTimeoutMs() const {
        if (!channel || done) {
            return -1;
        }
        struct timeval tv;
        struct timeval* tvp = ares_timeout(channel, nullptr, &tv);
        if (!tvp) {
            return -1;
        }
        int64_t ms = static_cast<int64_t>(tvp->tv_sec) * 1000 + (tvp->tv_usec + 999) / 1000;
        return ms <= 0 ? 1 : static_cast<int>(std::min<int64_t>(ms, INT_MAX));
    }

    DLLLOCAL const SocketResolvedHostByAddrInfo& getInfo() const {
        return info;
    }

private:
    DLLLOCAL int start(ExceptionSink* xsink) {
        if (qore_cares_library_init(xsink)) {
            return -1;
        }

        if (addr.ss_family != AF_INET && addr.ss_family != AF_INET6) {
            xsink->raiseException("GETHOSTBYADDR-ERROR", "invalid address family for reverse lookup: %d",
                addr.ss_family);
            return -1;
        }

        struct ares_options options = {};
        options.sock_state_cb = sockStateCallback;
        options.sock_state_cb_data = this;
        int optmask = ARES_OPT_SOCK_STATE_CB;
        QoreCaresDebugOptionStorage debug_storage;
        std::string debug_servers = qore_cares_debug_servers(options, optmask, debug_storage);

        int rc = qore_cares_init_channel(&channel, &options, optmask);
        if (rc != ARES_SUCCESS) {
            xsink->raiseException("GETHOSTBYADDR-ERROR", "ares_init_options() failed: %s", ares_strerror(rc));
            return -1;
        }
#if ARES_VERSION >= 0x012200
        // the channel's sockets stay open while an async I/O thread has them registered
        qore_cares_debug_transport(sockets, debug_storage);
        rc = sockets.install(channel);
        if (rc != ARES_SUCCESS) {
            xsink->raiseException("GETHOSTBYADDR-ERROR", "ares_set_socket_functions_ex() failed: %s",
                ares_strerror(rc));
            return -1;
        }
#endif
        rc = qore_cares_set_debug_servers(channel, debug_servers);
        if (rc != ARES_SUCCESS) {
            xsink->raiseException("GETHOSTBYADDR-ERROR", "ares_set_servers_ports_csv() failed: %s",
                ares_strerror(rc));
            return -1;
        }

        void* raw_addr = qore_get_in_addr(reinterpret_cast<struct sockaddr*>(&addr));
        info.length = addr.ss_family == AF_INET ? sizeof(struct in_addr) : sizeof(struct in6_addr);

        char ifname[INET6_ADDRSTRLEN];
        if (inet_ntop(addr.ss_family, raw_addr, ifname, sizeof(ifname))) {
            info.addresses.push_back(ifname);
        }

        started = true;
        ares_gethostbyaddr(channel, raw_addr, info.length, addr.ss_family, callback, this);
        return 0;
    }

    //! Destroys the channel and starts the lookup again on a new one after c-ares lost its query
    DLLLOCAL int restart(ExceptionSink* xsink) {
        if (++lost_query_restarts > QORE_CARES_MAX_LOST_QUERY_RESTARTS) {
            done = true;
            xsink->raiseException("GETHOSTBYADDR-ERROR", "the resolver lost the reverse lookup's query %u times",
                QORE_CARES_MAX_LOST_QUERY_RESTARTS);
            return -1;
        }
        // ares_destroy() ends the lost query with ARES_EDESTRUCTION, which is not the lookup's result
        restarting = true;
        ares_destroy(channel);
        restarting = false;
        channel = nullptr;
        // the destroyed channel's sockets are closed; the new channel reports its own
        fd_events.clear();
        started = false;
        // start() sets up the result again
        info = SocketResolvedHostByAddrInfo();
        info.family = addr.ss_family;
        return start(xsink);
    }

    DLLLOCAL void process() {
        std::vector<std::pair<int, int>> fds;
        getExtraFds(fds);
        qore_cares_process_fds(channel, fds);
    }

    DLLLOCAL void complete(int new_status, struct hostent* he) {
        if (restarting) {
            return;
        }
        info.status = new_status;
        if (info.status == ARES_SUCCESS && he) {
            info.family = he->h_addrtype;
            info.length = he->h_length;
            if (he->h_name && *he->h_name) {
                info.name = he->h_name;
            }
            if (he->h_aliases) {
                for (char** a = he->h_aliases; *a; ++a) {
                    info.aliases.push_back(*a);
                }
            }
            if (he->h_addr_list) {
                std::vector<std::string> addresses;
                char buf[INET6_ADDRSTRLEN];
                for (char** a = he->h_addr_list; *a; ++a) {
                    if (inet_ntop(he->h_addrtype, *a, buf, sizeof(buf))) {
                        addresses.push_back(buf);
                    }
                }
                if (!addresses.empty()) {
                    info.addresses = std::move(addresses);
                }
            }
        }
        done = true;
    }

    DLLLOCAL void updateFd(ares_socket_t socket_fd, int readable, int writable) {
        int events = 0;
        if (readable) {
            events |= SOCK_POLLIN;
        }
        if (writable) {
            events |= SOCK_POLLOUT;
        }
        int fd = static_cast<int>(socket_fd);
        if (events) {
            fd_events[fd] = events;
        } else {
            fd_events.erase(fd);
        }
    }

    DLLLOCAL static void callback(void* arg, int status, int, struct hostent* he) {
        reinterpret_cast<QoreCaresHostByAddrResolver*>(arg)->complete(status, he);
    }

    DLLLOCAL static void sockStateCallback(void* arg, ares_socket_t socket_fd, int readable, int writable) {
        reinterpret_cast<QoreCaresHostByAddrResolver*>(arg)->updateFd(socket_fd, readable, writable);
    }

    struct sockaddr_storage addr = {};
    socklen_t len = 0;
    ares_channel_t* channel = nullptr;
    std::unordered_map<int, int> fd_events;
    SocketResolvedHostByAddrInfo info;
    //! the number of times the lookup was started again after c-ares lost its query
    unsigned lost_query_restarts = 0;
    //! set while the channel is destroyed for a restart, whose ARES_EDESTRUCTION result is not the lookup's
    bool restarting = false;
    bool started = false;
    bool done = false;
#if ARES_VERSION >= 0x012200
    //! the channel's sockets; destroyed after the channel (see ~QoreCaresHostByAddrResolver())
    QoreCaresSockets sockets;
#endif
};

class QoreSocketControllerResolveHostByAddrPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerResolveHostByAddrPollOperation(const struct sockaddr_storage& addr, socklen_t len)
            : addr(addr), len(len) {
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
        if (!resolver) {
            resolver = std::make_unique<QoreCaresHostByAddrResolver>(addr, len);
        }

        int rc = resolver->continuePoll(xsink);
        if (*xsink || rc < 0) {
            done = true;
            resolver.reset();
            return nullptr;
        }
        if (rc) {
            return getResolverPollInfo(xsink);
        }

        info = resolver->getInfo();
        resolver.reset();
        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return done && info.status == ARES_SUCCESS ? qore_socket_resolved_hostbyaddr_to_hash(info) : QoreValue();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        if (done) {
            return "done";
        }
        return resolver ? "resolving-hostbyaddr" : "starting-hostbyaddr";
    }

    DLLLOCAL int getStatus() const {
        return info.status;
    }

private:
    DLLLOCAL QoreHashNode* getResolverPollInfo(ExceptionSink* xsink) const {
        std::vector<std::pair<int, int>> extra_fds;
        resolver->getExtraFds(extra_fds);
        QoreHashNode* rv = getSocketPollInfoHash(xsink, 0, extra_fds);
        if (*xsink) {
            return nullptr;
        }
        int poll_timeout_ms = resolver->getPollTimeoutMs();
        rv->setKeyValue("poll_timeout_ms", poll_timeout_ms >= 0 ? poll_timeout_ms : 1, xsink);
        return rv;
    }

    struct sockaddr_storage addr = {};
    socklen_t len = 0;
    std::unique_ptr<QoreCaresHostByAddrResolver> resolver;
    SocketResolvedHostByAddrInfo info;
    bool done = false;
};

QoreHashNode* qore_socket_resolve_hostbyaddr_asyncio(ExceptionSink* xsink, const struct sockaddr_storage& addr,
        socklen_t len, int timeout_ms) {
    ReferenceHolder<SocketPollOperationBase> poller_holder(
        new QoreSocketControllerResolveHostByAddrPollOperation(addr, len), xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreEventNotifier> notifier_holder(new QoreEventNotifier(xsink), xsink);
    if (*xsink || !notifier_holder->isValid()) {
        return nullptr;
    }
    QoreEventNotifier* notifier_raw = *notifier_holder;
    notifier_raw->ref();
    ReferenceHolder<QoreObject> sock_obj(new QoreObject(QC_EVENTNOTIFIER, getProgram(), notifier_raw), xsink);
    ReferenceHolder<QoreObject> op_obj(new QoreObject(QC_SOCKETPOLLOPERATION, getProgram(), *poller_holder), xsink);
    poller_holder->setSelf(*op_obj);
    QoreSocketControllerResolveHostByAddrPollOperation* poller =
        static_cast<QoreSocketControllerResolveHostByAddrPollOperation*>(*poller_holder);
    poller_holder.release();

    if (!*xsink) {
        qore_poll_op_set_member(op_obj, "sock", (*sock_obj)->objectRefSelf(), xsink);
        qore_poll_op_set_member(op_obj, "goal", new QoreStringNode("resolve-hostbyaddr"), xsink);
    }
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_exec_poll_operation(*sock_obj, *notifier_holder, *op_obj, timeout_ms, "resolveHostByAddr",
            xsink),
        xsink);
    if (*xsink) {
        return nullptr;
    }

    ValueHolder rv(poller->getOutput(), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (rv->isNothing()) {
        xsink->raiseException("GETHOSTBYADDR-ERROR", "gethostbyaddr() failed: %s",
            ares_strerror(poller->getStatus()));
        return nullptr;
    }
    if (rv->getType() != NT_HASH) {
        xsink->raiseException("GETHOSTBYADDR-ERROR", "expected a hash from async reverse address resolution, got '%s'",
            rv->getFullTypeName());
        return nullptr;
    }
    return rv.releaseAs<QoreHashNode>();
}

class QoreSocketControllerResolveNameInfoPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketControllerResolveNameInfoPollOperation(const struct sockaddr_storage& addr, socklen_t len,
            AbstractAsyncAction* action)
            : addr(addr), len(len), action(action) {
    }

    DLLLOCAL virtual ~QoreSocketControllerResolveNameInfoPollOperation() {
        ExceptionSink xsink;
        cleanupAction(&xsink);
        if (xsink) {
            xsink.clear();
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        done = true;
        resolver.reset();
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }
        if (!resolver) {
            resolver = std::make_unique<QoreCaresNameInfoResolver>(addr, len);
        }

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
        return done
            ? qore_socket_private::makeAddrInfo(addr, len, std::string(), hostname.empty() ? nullptr : hostname.c_str())
            : QoreValue();
    }

    DLLLOCAL virtual bool handleCompletion(bool canceled, const QoreHashNode* ex_hash,
            ExceptionSink* xsink) override {
        if (!action) {
            return false;
        }

        if (canceled) {
            action->executeError("QOREADDRINFO-CANCELLED", "async reverse address resolution was canceled", xsink);
            cleanupAction(xsink);
            return true;
        }

        if (ex_hash) {
            const char* err = "QOREADDRINFO-GETNAMEINFO-ERROR";
            const char* desc = "async reverse address resolution failed";
            // note: these values can be held in inline short string storage, which has no
            // QoreStringNode; the helpers must stay in scope while "err" and "desc" are used below
            QoreStringDataHelper err_v(ex_hash->getKeyValue("err"));
            QoreStringDataHelper desc_v(ex_hash->getKeyValue("desc"));
            if (err_v) {
                err = err_v.c_str();
            }
            if (desc_v) {
                desc = desc_v.c_str();
            }
            // the argument too, as the synchronous call raises it: a name lookup error has the resolver's status in
            // it
            action->executeErrorArg(err, desc, ex_hash->getKeyValue("arg").refSelf(), xsink);
            cleanupAction(xsink);
            return true;
        }

        ValueHolder rv(getOutput(), xsink);
        if (*xsink) {
            action->executeError("QOREADDRINFO-GETNAMEINFO-ERROR",
                "async reverse address resolution completed with an exception while retrieving output", xsink);
            cleanupAction(xsink);
            return true;
        }
        if (rv->isNothing()) {
            action->executeError("QOREADDRINFO-GETNAMEINFO-ERROR",
                "async reverse address resolution completed without returning address info", xsink);
            cleanupAction(xsink);
            return true;
        }
        if (rv->getType() != NT_HASH) {
            QoreString desc;
            desc.sprintf("expected a hash from async reverse address resolution, got '%s'", rv->getFullTypeName());
            action->executeError("QOREADDRINFO-GETNAMEINFO-ERROR", desc.c_str(), xsink);
            cleanupAction(xsink);
            return true;
        }
        action->execute(rv.release(), xsink);
        cleanupAction(xsink);
        return true;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        if (done) {
            return "done";
        }
        return resolver ? "resolving-nameinfo" : "starting-nameinfo";
    }

private:
    DLLLOCAL QoreHashNode* getResolverPollInfo(ExceptionSink* xsink) const {
        std::vector<std::pair<int, int>> extra_fds;
        resolver->getExtraFds(extra_fds);
        QoreHashNode* rv = getSocketPollInfoHash(xsink, 0, extra_fds);
        if (*xsink) {
            return nullptr;
        }
        int poll_timeout_ms = resolver->getPollTimeoutMs();
        rv->setKeyValue("poll_timeout_ms", poll_timeout_ms >= 0 ? poll_timeout_ms : 1, xsink);
        return rv;
    }

    DLLLOCAL void cleanupAction(ExceptionSink* xsink) {
        if (action) {
            action->deref(xsink);
            action = nullptr;
        }
    }

    struct sockaddr_storage addr = {};
    socklen_t len = 0;
    std::unique_ptr<QoreCaresNameInfoResolver> resolver;
    std::string hostname;
    AbstractAsyncAction* action = nullptr;
    bool done = false;
};

QoreFuture* qore_socket_resolve_nameinfo_asyncio_future(ExceptionSink* xsink, const struct sockaddr_storage& addr,
        socklen_t len, int timeout_ms) {
    ReferenceHolder<QorePromise> promise(new QorePromise(), xsink);
    ReferenceHolder<QoreFuture> future(promise->getFuture(xsink), xsink);
    if (*xsink || !future) {
        return nullptr;
    }

    ReferenceHolder<AbstractAsyncAction> action(new PromiseAction(*promise, nullptr), xsink);
    ReferenceHolder<SocketPollOperationBase> poller_holder(
        new QoreSocketControllerResolveNameInfoPollOperation(addr, len, action.release()), xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreEventNotifier> notifier_holder(new QoreEventNotifier(xsink), xsink);
    if (*xsink || !notifier_holder->isValid()) {
        return nullptr;
    }
    QoreEventNotifier* notifier_raw = *notifier_holder;
    notifier_raw->ref();
    ReferenceHolder<QoreObject> sock_obj(new QoreObject(QC_EVENTNOTIFIER, getProgram(), notifier_raw), xsink);
    ReferenceHolder<QoreObject> op_obj(new QoreObject(QC_SOCKETPOLLOPERATION, getProgram(), *poller_holder), xsink);
    poller_holder->setSelf(*op_obj);
    poller_holder.release();

    if (!*xsink) {
        qore_poll_op_set_member(op_obj, "sock", (*sock_obj)->objectRefSelf(), xsink);
        qore_poll_op_set_member(op_obj, "goal", new QoreStringNode("resolve-nameinfo"), xsink);
    }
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

    const std::string& socket_hash = notifier_holder->getIoIdentityHash();

    std::string owner("QoreDNS::getnameinfo_async:");
    owner += socket_hash;

    std::string key(owner);
    key += ':';
    key += std::to_string(++qore_socket_sync_exec_seq);

    ReferenceHolder<QoreHashNode> info(new QoreHashNode(hashdeclSocketPollOperationInfo, xsink), xsink);
    // as it is: a socket that another thread deletes counts as closed for the operation (qore#7779)
    qore_hash_private::setKeyValueAsStored(**info, "sock", (*sock_obj)->objectRefSelf(), xsink);
    qore_hash_private::setKeyValueAsStored(**info, "spop", (*op_obj)->objectRefSelf(), xsink);
    info->setKeyValue("owner", new QoreStringNode(owner), xsink);
    info->setKeyValue("key", new QoreStringNode(key), xsink);
    info->setKeyValue("to", timeout_ms, xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreObject> queue_obj(ctrl->submit(*ctl_obj, info.release(), false, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    return future.release();
}

QoreCaresNameInfoResolver::QoreCaresNameInfoResolver(const struct sockaddr_storage& addr, socklen_t len, int flags)
        : addr(addr), len(len), flags(flags) {
}

QoreCaresNameInfoResolver::~QoreCaresNameInfoResolver() {
    if (channel) {
        ares_destroy(channel);
        channel = nullptr;
    }
}

int QoreCaresNameInfoResolver::continuePoll(ExceptionSink* xsink) {
    if (!started && start(xsink)) {
        return -1;
    }
    if (done) {
        return 0;
    }

    return qore_cares_poll_query(channel, done, xsink, [&] { process(); }, [&] { return restart(xsink); });
}

int QoreCaresNameInfoResolver::restart(ExceptionSink* xsink) {
    if (++lost_query_restarts > QORE_CARES_MAX_LOST_QUERY_RESTARTS) {
        done = true;
        xsink->raiseException("QOREADDRINFO-GETNAMEINFO-ERROR", "the resolver lost the lookup's query %u times",
            QORE_CARES_MAX_LOST_QUERY_RESTARTS);
        return -1;
    }
    // ares_destroy() ends the lost query with ARES_EDESTRUCTION, which is not the lookup's result
    restarting = true;
    ares_destroy(channel);
    restarting = false;
    channel = nullptr;
    // the destroyed channel's sockets are closed; the new channel reports its own
    fd_events.clear();
    started = false;
    status = ARES_SUCCESS;
    return start(xsink);
}

void QoreCaresNameInfoResolver::getExtraFds(std::vector<std::pair<int, int>>& fds) const {
    if (!channel || done) {
        return;
    }

    for (auto& [fd, events] : fd_events) {
        fds.push_back({fd, events});
    }
}

int QoreCaresNameInfoResolver::getPollTimeoutMs() const {
    if (!channel || done) {
        return -1;
    }

    struct timeval tv;
    struct timeval* tvp = ares_timeout(channel, nullptr, &tv);
    if (!tvp) {
        return -1;
    }
    int64_t ms = static_cast<int64_t>(tvp->tv_sec) * 1000 + (tvp->tv_usec + 999) / 1000;
    return ms <= 0 ? 1 : static_cast<int>(std::min<int64_t>(ms, INT_MAX));
}

int QoreCaresNameInfoResolver::start(ExceptionSink* xsink) {
    if (qore_cares_library_init(xsink)) {
        return -1;
    }

    struct ares_options options = {};
    options.sock_state_cb = sockStateCallback;
    options.sock_state_cb_data = this;
    int optmask = ARES_OPT_SOCK_STATE_CB;
    QoreCaresDebugOptionStorage debug_storage;
    std::string debug_servers = qore_cares_debug_servers(options, optmask, debug_storage);

    int rc = qore_cares_init_channel(&channel, &options, optmask);
    if (rc != ARES_SUCCESS) {
        xsink->raiseException("QOREADDRINFO-GETNAMEINFO-ERROR", "ares_init_options() failed: %s",
            ares_strerror(rc));
        return -1;
    }
#if ARES_VERSION >= 0x012200
    // the channel's sockets stay open while an async I/O thread has them registered
    qore_cares_debug_transport(sockets, debug_storage);
    rc = sockets.install(channel);
    if (rc != ARES_SUCCESS) {
        xsink->raiseException("QOREADDRINFO-GETNAMEINFO-ERROR", "ares_set_socket_functions_ex() failed: %s",
            ares_strerror(rc));
        return -1;
    }
#endif
    rc = qore_cares_set_debug_servers(channel, debug_servers);
    if (rc != ARES_SUCCESS) {
        xsink->raiseException("QOREADDRINFO-GETNAMEINFO-ERROR", "ares_set_servers_ports_csv() failed: %s",
            ares_strerror(rc));
        return -1;
    }

    started = true;
    ares_socklen_t alen = len ? static_cast<ares_socklen_t>(len)
        : static_cast<ares_socklen_t>(qore_get_in_len(reinterpret_cast<struct sockaddr*>(&addr)));
    ares_getnameinfo(channel, reinterpret_cast<const struct sockaddr*>(&addr), alen, flags, callback, this);
    return 0;
}

void QoreCaresNameInfoResolver::process() {
    std::vector<std::pair<int, int>> fds;
    getExtraFds(fds);
    qore_cares_process_fds(channel, fds);
}

void QoreCaresNameInfoResolver::callback(void* arg, int status, int, char* node, char*) {
    reinterpret_cast<QoreCaresNameInfoResolver*>(arg)->complete(status, node);
}

void QoreCaresNameInfoResolver::sockStateCallback(void* arg, ares_socket_t socket_fd, int readable, int writable) {
    reinterpret_cast<QoreCaresNameInfoResolver*>(arg)->updateFd(socket_fd, readable, writable);
}

void QoreCaresNameInfoResolver::updateFd(ares_socket_t socket_fd, int readable, int writable) {
    int events = 0;
    if (readable) {
        events |= SOCK_POLLIN;
    }
    if (writable) {
        events |= SOCK_POLLOUT;
    }
    int fd = static_cast<int>(socket_fd);
    if (events) {
        fd_events[fd] = events;
    } else {
        fd_events.erase(fd);
    }
}

void QoreCaresNameInfoResolver::complete(int new_status, char* node) {
    if (restarting) {
        return;
    }
    status = new_status;
    if (status == ARES_SUCCESS && node && *node) {
        hostname = node;
    }
    done = true;
}

// --- Happy Eyeballs (RFC 8305) async poll state ---

#ifdef DEBUG
QoreDbgHappyEyeballsCounters qore_dbg_he_counters;

//! the index of an address family in QoreDbgHappyEyeballsCounters
static int qore_dbg_he_family_idx(int family) {
    return family == AF_INET6 ? 1 : 0;
}
#endif

SocketConnectInetHappyEyeballsPollState::SocketConnectInetHappyEyeballsPollState(ExceptionSink* xsink,
        qore_socket_private* sock, const char* host, const char* service, int family, int type, int protocol,
        QoreSandboxManager* sandbox_manager)
        : sock(sock), sandbox_manager(qore_socket_ref_sandbox_manager(sandbox_manager)), host(host),
            service(service) {
    assert(xsink);

    this->family = q_get_af(family);
    this->type = q_get_sock_type(type);
    this->protocol = protocol;

    // close socket if already open
    qore_socket_close_private_from_controller(sock);
    // a close of the socket or a descriptor given to it by another caller from now on ends the operation (qore#7003)
    sock_gen = sock->startConnectGeneration();

    destinations = std::make_shared<QoreConnectionDestinations>();

    // a connection to a proxy is made for another destination, which the sandbox must allow as well
    sock->takeSandboxProxyTarget(via_host, via_service);
    if (!this->sandbox_manager) {
        // without a sandbox, the destination is not resolved: the proxy resolves it
        if (!via_host.empty()) {
            destinations->addUnresolved(via_host.c_str(), QSEC_NET_TCP);
        }
        via_host.clear();
    }

    sock->do_resolve_event(host, service);
}

SocketConnectInetHappyEyeballsPollState::~SocketConnectInetHappyEyeballsPollState() {
    closeAllFds();
}

#ifdef DEBUG
static void qore_socket_dbg_before_adopt(int where);
#endif

int SocketConnectInetHappyEyeballsPollState::continuePoll(ExceptionSink* xsink) {
    if (he_state == HEBS_RESOLVING) {
#ifdef DEBUG
        // a test closes the socket here, while the connection has no descriptor, as another thread can
        if (void (*hook)() = qore_dbg_connect_in_resolve.load(std::memory_order_acquire)) {
            hook();
        }
#endif
        if (socketChanged()) {
            qore_socket_raise_canceled("connect", xsink);
            return -1;
        }
        int rc = continueResolve(xsink);
        if (*xsink || rc) {
            return *xsink ? -1 : SOCK_POLLIN;
        }

        rc = startNextConnect(xsink);
        if (rc < 0 && !*xsink) {
            raiseConnectErrorOrClosed(xsink);
        }
        if (rc <= 0) {
            if (rc == 0) {
                he_state = HEBS_CONNECTED;
                assignWinner(xsink);
            }
            return rc;
        }
        // A non-blocking TCP connect() returns EINPROGRESS also where the handshake completes within the call, as
        // on the loopback interface (and often on a LAN), so the attempt is checked at once, by the checks below that
        // run when the descriptor is writable: such a connection completes in this step, with no registration and no
        // pass of the event loop.  The checks handle a failed attempt too, which they must: the check reads (and so
        // clears) the socket's pending error, so a failure it found cannot be left to a later check.  In the first
        // connect state, an attempt still in progress waits for the stagger before the next address is tried, as
        // before.
#ifdef DEBUG
        if (qore_dbg_connect_no_immediate_check.load(std::memory_order_relaxed)) {
            he_state = HEBS_RACING;
            return SOCK_POLLOUT;
        }
        if (qore_dbg_connect_complete_before_immediate_check.load(std::memory_order_relaxed)) {
            // the check below finds a result only if the attempt has one: on Linux a loopback connection is
            // refused within connect(), on macOS only after it returns; waits for the attempt's own readiness (the
            // timeout only bounds a regression)
            assert(!active_attempts.empty());
            struct pollfd pfd;
            pfd.fd = active_attempts.back().fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            while (qore_poll_compat(&pfd, 1, 5000) < 0 && errno == EINTR) {
            }
        }
#endif
        he_state = HEBS_FIRST_CONNECT;
    }

    if (he_state == HEBS_CONNECTED) {
        return 0;
    }

#ifdef DEBUG
    // a test closes the socket here, as another thread can while the step runs
    if (void (*hook)() = qore_dbg_connect_before_check_attempts.load(std::memory_order_acquire)) {
        hook();
    }
#endif

    // the socket was closed, or given another descriptor, since the operation last gave it one (by another thread,
    // while the step runs): the connection is not continued (qore#6962, qore#7003)
    if (socketChanged()) {
        closeAllFds();
        qore_socket_raise_canceled("connect", xsink);
        return -1;
    }

#ifdef DEBUG
    // a test closes the socket here, after the step's check of the socket, as another thread can
    if (void (*hook)() = qore_dbg_connect_after_socket_check.load(std::memory_order_acquire)) {
        hook();
    }
#endif

    // Check all active attempts for completion
    for (size_t i = 0; i < active_attempts.size(); ++i) {
        if (active_attempts[i].fd == QORE_INVALID_SOCKET) {
            continue;
        }
        int rc;
#ifdef DEBUG
        // a test makes the attempt that the socket took over fail once another attempt is in progress
        bool other_active = false;
        for (size_t j = 0; j < active_attempts.size(); ++j) {
            if (j != i && active_attempts[j].fd != QORE_INVALID_SOCKET) {
                other_active = true;
                break;
            }
        }
        if (active_attempts[i].sock_hold && other_active
                && qore_dbg_connect_fail_held_attempt.exchange(false, std::memory_order_acq_rel)) {
            qore_socket_set_raw_error(ECONNREFUSED);
            rc = -1;
        } else
#endif
        rc = checkAttempt(i);
        if (rc < 0) {
            // the error is taken before the attempt is given up, which makes system calls of its own
            last_error = sock_get_raw_error();
        }
        if (rc == 0) {
            // Connected!
            winning_idx = (int)i;
            he_state = HEBS_CONNECTED;
            assignWinner(xsink);
            return *xsink ? -1 : 0;
        }
        if (rc < 0) {
            // Failed — close this fd
            int fd = active_attempts[i].fd;
            active_attempts[i].fd = QORE_INVALID_SOCKET;
            fd_set_changed = true;
            if (active_attempts[i].sock_hold) {
                // the socket took the descriptor over (qore#6962): it is given up through the socket, and then by
                // the release of the attempt's hold, which closes it if the socket has closed it meanwhile.  Another
                // active fd becomes the socket's descriptor so isOpen() remains true; the failed one can be
                // registered in an async I/O thread's event loop, which holds it open until it has removed it
                ConnAttempt* next = nullptr;
                for (auto& a : active_attempts) {
                    if (a.fd != QORE_INVALID_SOCKET) {
                        next = &a;
                        break;
                    }
                }
                bool released = releasePrimaryFd(fd, next);
                sock->releaseAttemptHold(active_attempts[i].sock_hold);
                if (!released) {
                    // the socket was closed since the step checked it (by another thread, whose close can be what
                    // made the attempt fail, as its shutdown does): the connection fails as closed
                    closeAllFds();
                    qore_socket_raise_canceled("connect", xsink);
                    return -1;
                }
            } else {
                // an extra fd of the operation: an async I/O thread that has it registered closes it when it has
                // removed it
                assert(active_attempts[i].owned);
                qore_owned_descriptor_release(active_attempts[i].owned);
            }
#if defined(DEBUG) && !defined(_Q_WINDOWS)
            qore_socket_dbg_errno_after_connect_close();
#endif
        }
    }

    // Check if any attempts are still in progress
    bool any_active = false;
    for (auto& a : active_attempts) {
        if (a.fd != QORE_INVALID_SOCKET) {
            any_active = true;
            break;
        }
    }

    // Start next connection attempt when:
    // 1. The 250ms timer has fired (he_state == HEBS_RACING), OR
    // 2. All current attempts have already failed (need to try next immediately)
    // On the first call (HEBS_FIRST_CONNECT) with an attempt still in progress,
    // we return SOCK_POLLOUT to honor the 250ms stagger before starting the next address.
    if (next_addr_idx < sorted_addrs.size() && (he_state == HEBS_RACING || !any_active)) {
        int rc = startNextConnect(xsink);
        if (*xsink) {
            // the attempt that is the socket's descriptor is released like the others; closeAllFds() leaves it to
            // the socket
            for (auto& a : active_attempts) {
                if (a.fd != QORE_INVALID_SOCKET && a.sock_hold) {
                    int fd = a.fd;
                    a.fd = QORE_INVALID_SOCKET;
                    // the result does not matter here: the step fails with the exception that it has already, and a
                    // refusal means that the socket was closed meanwhile, whose close then releases the descriptor;
                    // the attempt's hold is released in either case, which closes the descriptor only if the socket
                    // gave it up
                    releasePrimaryFd(fd, nullptr);
                    sock->releaseAttemptHold(a.sock_hold);
                    break;
                }
            }
            closeAllFds();
            return -1;
        }
        if (rc == 0) {
            // Immediate connection
            he_state = HEBS_CONNECTED;
            assignWinner(xsink);
            return *xsink ? -1 : 0;
        }
    }

    // Recheck if any attempts are still active (startNextConnect may have added new ones)
    any_active = false;
    for (auto& a : active_attempts) {
        if (a.fd != QORE_INVALID_SOCKET) {
            any_active = true;
            break;
        }
    }

    if (!any_active) {
        // every attempt failed: the attempt that was the socket's descriptor gave it up through releasePrimaryFd(),
        // unless the socket was closed meanwhile, which is then the error
        raiseConnectErrorOrClosed(xsink);
        return -1;
    }

    he_state = HEBS_RACING;
    return SOCK_POLLOUT;
}

void SocketConnectInetHappyEyeballsPollState::getExtraFds(std::vector<std::pair<int, int>>& fds) const {
    if (he_state == HEBS_RESOLVING) {
        if (resolver) {
            resolver->getExtraFds(fds);
        }
        return;
    }

    // Return all active fds that the socket has not taken over: its own descriptor is polled as the socket's, and the
    // number of one that the socket has closed can belong to another descriptor (qore#6962)
    for (auto& a : active_attempts) {
        if (a.fd != QORE_INVALID_SOCKET && !a.sock_hold) {
            fds.push_back({a.fd, SOCK_POLLOUT});
        }
    }
}

std::vector<ExtraWaitFd> SocketConnectInetHappyEyeballsPollState::getExtraWaitFds() {
    std::vector<std::pair<int, int>> fds;
    getExtraFds(fds);
    std::vector<ExtraWaitFd> rv;
    rv.reserve(fds.size());
    for (const auto& [fd, events] : fds) {
        rv.push_back({fd, (events & SOCK_POLLIN) != 0, (events & SOCK_POLLOUT) != 0});
    }
    return rv;
}

int SocketConnectInetHappyEyeballsPollState::getPollTimeoutMs() const {
    if (he_state == HEBS_RESOLVING) {
        return resolver ? resolver->getPollTimeoutMs() : 1;
    }
    // The RFC 8305 stagger only has to be armed while an address is still waiting for
    // an attempt; once every address has a connect in flight there is nothing left for
    // the timer to start, and the attempt fds themselves drive the operation.
    return he_state == HEBS_RACING && hasPendingAddresses() ? HAPPY_EYEBALLS_DELAY_MS : -1;
}

int SocketConnectInetHappyEyeballsPollState::getPrimaryPollEvents(int rc) const {
    return he_state == HEBS_RESOLVING ? 0 : rc;
}

int SocketConnectInetHappyEyeballsPollState::continueProxyTargetCheck(ExceptionSink* xsink) {
    if (!resolver) {
        resolver.reset(new QoreCaresAddrInfoResolver(via_host, via_service, AF_UNSPEC, type, protocol));
    }

    int rc = resolver->continuePoll(xsink);
    if (*xsink || rc) {
        return *xsink ? -1 : rc;
    }

    // the proxy resolves the destination itself, so every address the name resolves to has to be allowed
    const std::vector<SocketResolvedAddrInfo>& via_addrs = resolver->getAddresses();
    if (via_addrs.empty()) {
        xsink->raiseException("NETWORK-ACCESS-DENIED", "cannot check proxy destination '%s' against the sandbox: "
            "the host name has no addresses", via_host.c_str());
        return -1;
    }
    for (const SocketResolvedAddrInfo& ai : via_addrs) {
        int proto = qore_socket_sandbox_proto(ai.family, ai.socktype);
        if (!sandbox_manager->checkNetworkAccess(via_host.c_str(), reinterpret_cast<const struct sockaddr*>(&ai.addr),
                ai.addrlen, proto, xsink)) {
            return -1;
        }
        // the proxy can connect to any of the addresses
        destinations->add(via_host.c_str(), reinterpret_cast<const struct sockaddr*>(&ai.addr), ai.addrlen, proto);
    }
    resolver.reset();
    via_host.clear();
    return 0;
}

int SocketConnectInetHappyEyeballsPollState::continueResolve(ExceptionSink* xsink) {
    if (!via_host.empty()) {
        int rc = continueProxyTargetCheck(xsink);
        if (*xsink || rc) {
            return *xsink ? -1 : rc;
        }
    }

    if (!resolver) {
        resolver.reset(new QoreCaresAddrInfoResolver(host, service, family, type, protocol));
    }

    int rc = resolver->continuePoll(xsink);
    if (*xsink || rc) {
        return *xsink ? -1 : rc;
    }

    return finishResolve(xsink);
}

int SocketConnectInetHappyEyeballsPollState::finishResolve(ExceptionSink* xsink) {
    addrs = resolver->getAddresses();
    resolver.reset();
    if (addrs.empty()) {
        // the name has no address: a definite answer, as for ARES_ENODATA
        xsink->raiseExceptionArg("QOREADDRINFO-GETINFO-ERROR", qore_cares_error_arg(ARES_ENODATA),
            "ares_getaddrinfo(node: '%s', service: '%s', address_family: %d='%s') returned no addresses",
            host.c_str(), service.c_str(), family, q_af_to_str(family));
        return -1;
    }

    // emit all "resolved" events
    if (sock->hasEventQueue()) {
        for (auto& ai : addrs) {
            sock->do_resolved_event(reinterpret_cast<const struct sockaddr*>(&ai.addr));
        }
    }

    prt = q_get_port_from_addr(reinterpret_cast<const struct sockaddr*>(&addrs.front().addr));

    std::vector<size_t> v6, v4, other;
    for (size_t i = 0; i < addrs.size(); ++i) {
        if (addrs[i].family == AF_INET6) {
            v6.push_back(i);
        } else if (addrs[i].family == AF_INET) {
            v4.push_back(i);
        } else {
            other.push_back(i);
        }
    }

    multi_family = !v6.empty() && !v4.empty();

    size_t i6 = 0, i4 = 0;
    while (i6 < v6.size() || i4 < v4.size()) {
        if (i6 < v6.size()) {
            sorted_addrs.push_back(v6[i6++]);
        }
        if (i4 < v4.size()) {
            sorted_addrs.push_back(v4[i4++]);
        }
    }
    for (size_t i : other) {
        sorted_addrs.push_back(i);
    }

    he_state = HEBS_FIRST_CONNECT;

    printd(5, "SocketConnectInetHappyEyeballsPollState::finishResolve() host: %s service: %s addrs: %zu "
        "multi_family: %d\n", host.c_str(), service.c_str(), sorted_addrs.size(), (int)multi_family);
    return 0;
}

int SocketConnectInetHappyEyeballsPollState::startNextConnect(ExceptionSink* xsink) {
    while (next_addr_idx < sorted_addrs.size()) {
        SocketResolvedAddrInfo& p = addrs[sorted_addrs[next_addr_idx]];

        // Check sandbox network security restrictions on every resolved address; the host name lets an allowed
        // host pattern apply
        if (sandbox_manager) {
            if (!sandbox_manager->checkNetworkAccess(host.c_str(), reinterpret_cast<const struct sockaddr*>(&p.addr),
                    p.addrlen, qore_socket_sandbox_proto(p.family, p.socktype), xsink)) {
                return -1;
            }
        }

        sock->do_connect_event(p.family, reinterpret_cast<const struct sockaddr*>(&p.addr), host.c_str(),
            service.c_str(), prt);

        int fd = create_nonblocking_socket(p.family, p.socktype, p.protocol);
        if (fd == QORE_INVALID_SOCKET) {
            last_error = sock_get_raw_error();
            ++next_addr_idx;
            continue;
        }
        // the attempt's descriptor is an owned descriptor from the start: an attempt that is not the socket's
        // descriptor is an extra fd of the operation, which an async I/O thread can hold open while it has it
        // registered, and the attempt gives it up on every path
        ConnAttempt a;
        a.fd = fd;
        a.addr_idx = next_addr_idx;
        try {
            a.owned = qore_owned_descriptor_create(fd);
        } catch (...) {
            qore_socket_private::closeDescriptor(fd);
            throw;
        }

#ifdef DEBUG
        {
            int fi = qore_dbg_he_family_idx(p.family);
            qore_dbg_he_counters.started[fi].fetch_add(1, std::memory_order_relaxed);
            for (const auto& other : active_attempts) {
                if (other.fd != QORE_INVALID_SOCKET) {
                    qore_dbg_he_counters.started_while_racing[fi].fetch_add(1, std::memory_order_relaxed);
                    break;
                }
            }
        }
#endif
        int rc;
        while (true) {
            rc = ::connect(fd, reinterpret_cast<const struct sockaddr*>(&p.addr), p.addrlen);
            if (!rc || sock_get_error() != EINTR) {
                break;
            }
        }
        if (rc == 0) {
            // Immediate connection
            active_attempts.push_back(std::move(a));
            winning_idx = (int)(active_attempts.size() - 1);
            ++next_addr_idx;
            fd_set_changed = true;
            return 0;
        }

#ifdef _Q_WINDOWS
        if (sock_get_error() != EAGAIN) {
#else
        if (errno != EINPROGRESS && errno != EAGAIN) {
#endif
            last_error = sock_get_raw_error();
            // the descriptor was never registered
            qore_owned_descriptor_release(a.owned);
            ++next_addr_idx;
            continue;
        }

        active_attempts.push_back(std::move(a));
        ++next_addr_idx;
        fd_set_changed = true;

        // Assign first racing fd to sock->sock so isOpen() returns true; the socket takes the attempt's descriptor
        // over
        if (sock->sock == QORE_INVALID_SOCKET) {
#ifdef DEBUG
            qore_socket_dbg_before_adopt(4);
#endif
            if (!sock->setDescriptorIfGeneration(sock_gen, fd, active_attempts.back().owned, true,
                    &active_attempts.back().sock_hold, &sock_gen)) {
                // the socket was closed since the operation started: it takes no descriptor (qore#7003)
                closeAllFds();
                qore_socket_raise_canceled("connect", xsink);
                return -1;
            }
            sock->resetCloseInterrupt();
        }

        return 1; // in progress
    }

    return -1; // no more addresses
}

void SocketConnectInetHappyEyeballsPollState::raiseConnectError(ExceptionSink* xsink) const {
    qore_socket_error_intern(last_error ? last_error : sock_get_raw_error(), xsink, "SOCKET-CONNECT-ERROR",
        "error in connect()", nullptr, host.c_str(), service.c_str());
}

int SocketConnectInetHappyEyeballsPollState::checkAttempt(size_t idx) {
    assert(idx < active_attempts.size());
    int fd = active_attempts[idx].fd;
    assert(fd != QORE_INVALID_SOCKET);

    return qore_socket_check_connect_ready(fd);
}

void SocketConnectInetHappyEyeballsPollState::assignWinner(ExceptionSink* xsink) {
    assert(winning_idx >= 0 && winning_idx < (int)active_attempts.size());
    auto& winner = active_attempts[winning_idx];
    assert(winner.fd != QORE_INVALID_SOCKET);

    SocketResolvedAddrInfo& wp = addrs[sorted_addrs[winner.addr_idx]];

#ifdef DEBUG
    // the other attempts still active are in progress: an attempt that failed has been given up already; they are
    // counted once the winner is decided, also when the socket then turns out to have been closed or changed, as
    // closeAllFds() counts no attempt after a winner (qore#7054)
    for (size_t i = 0; i < active_attempts.size(); ++i) {
        if ((int)i != winning_idx && active_attempts[i].fd != QORE_INVALID_SOCKET) {
            qore_dbg_he_counters.lost_in_progress[qore_dbg_he_family_idx(
                addrs[sorted_addrs[active_attempts[i].addr_idx]].family)].fetch_add(1, std::memory_order_relaxed);
        }
    }

    // a test closes the socket here, as another thread can after the step has checked it
    if (void (*hook)() = qore_dbg_connect_before_assign_winner.load(std::memory_order_acquire)) {
        hook();
    }
#endif

    // the socket was closed, or given another descriptor, since the operation last gave it one: it takes no
    // descriptor, whether the winner is the attempt that it took over (which has the descriptor only by its hold) or
    // another one, and the connection fails as closed (qore#6962, qore#7003)
    if (socketChanged()) {
        closeAllFds();
        qore_socket_raise_canceled("connect", xsink);
        return;
    }

    // Assign winning fd to socket (may already be sock->sock if first attempt won); the socket takes the winner's
    // descriptor over, only if it has not been closed meanwhile (the checks with the socket's generation are made
    // with its close lock held, where a close changes it)
    if (sock->sock != winner.fd) {
        int old_primary = sock->sock;
        if (old_primary == QORE_INVALID_SOCKET) {
#ifdef DEBUG
            qore_socket_dbg_before_adopt(1);
#endif
            if (!sock->setDescriptorIfGeneration(sock_gen, winner.fd, winner.owned, true, nullptr, &sock_gen)) {
                closeAllFds();
                qore_socket_raise_canceled("connect", xsink);
                return;
            }
        } else {
            // the previous primary attempt is given up through the socket: an async I/O thread can have it
            // registered, and holds it open until it has removed it; the attempt's hold is released after the
            // socket has given the descriptor up, which leaves its close to the hold
            ConnAttempt* old = nullptr;
            for (auto& a : active_attempts) {
                if (a.sock_hold) {
                    old = &a;
                    a.fd = QORE_INVALID_SOCKET;
                    break;
                }
            }
            bool close_old = false;
#ifdef DEBUG
            qore_socket_dbg_before_adopt(2);
#endif
            bool replaced = sock->replaceDescriptor(old_primary, winner.fd, close_old, &winner.owned, nullptr,
                &sock_gen, &sock_gen);
            if (replaced && close_old) {
                qore_socket_private::closeDescriptor(old_primary);
            }
            if (old) {
                sock->releaseAttemptHold(old->sock_hold);
            }
            if (!replaced) {
                // a concurrent close released the previous descriptor: the socket takes no descriptor
                closeAllFds();
                qore_socket_raise_canceled("connect", xsink);
                return;
            }
        }
    }
    winner.fd = QORE_INVALID_SOCKET;
    winner.owned.reset();
    // the socket has the winner's descriptor: the attempt has no use for it any more
    sock->releaseAttemptHold(winner.sock_hold);
#ifdef DEBUG
    // a test closes the socket here, as another thread can after the socket took the descriptor
    if (void (*hook)() = qore_dbg_connect_before_connected.load(std::memory_order_acquire)) {
        hook();
    }
#endif
    // the connection leads to the address connected to, and, for a proxy, to the destination the proxy connects to
    assert(destinations);
    if (destinations) {
        destinations->add(host.c_str(), reinterpret_cast<const struct sockaddr*>(&wp.addr), wp.addrlen,
            qore_socket_sandbox_proto(wp.family, wp.socktype));
    }
    // the connection's state, host name, destinations and connected event are set with the socket's close lock held,
    // only if the socket was not closed since it took the descriptor; otherwise the connection fails as closed
    // (qore#7003)
    if (!sock->setConnectedIfGeneration(sock_gen, wp.family, wp.socktype, wp.protocol, prt, host.c_str(),
            std::move(destinations))) {
        closeAllFds();
        qore_socket_raise_canceled("connect", xsink);
        return;
    }
#ifdef DEBUG
    // a test closes the socket here, as another thread can after the connection was made
    if (void (*hook)() = qore_dbg_connect_after_connected.load(std::memory_order_acquire)) {
        hook();
    }
#endif

    // Close all other fds
    closeAllFds();

    sock->applyTcpUserTimeout(wp.family, wp.socktype);

    printd(5, "SocketConnectInetHappyEyeballsPollState::assignWinner() host: %s family: %s\n",
        host.c_str(), q_af_to_str(wp.family));
}

#ifdef DEBUG
std::atomic<bool> qore_dbg_connect_no_immediate_check{false};
std::atomic<bool> qore_dbg_socket_force_v6only{false};
std::atomic<bool> qore_dbg_connect_complete_before_immediate_check{false};
std::atomic<void (*)()> qore_dbg_connect_before_check_attempts{nullptr};
std::atomic<void (*)()> qore_dbg_connect_after_socket_check{nullptr};
std::atomic<void (*)()> qore_dbg_connect_before_assign_winner{nullptr};
std::atomic<void (*)(int)> qore_dbg_connect_before_adopt{nullptr};
std::atomic<void (*)()> qore_dbg_connect_in_resolve{nullptr};
std::atomic<bool> qore_dbg_connect_fail_held_attempt{false};
std::atomic<void (*)()> qore_dbg_connect_before_connected{nullptr};
std::atomic<void (*)()> qore_dbg_connect_after_connected{nullptr};
std::atomic<void (*)()> qore_dbg_before_close_wakes{nullptr};
std::atomic<void (*)()> qore_dbg_unix_connect_before_adopt{nullptr};
std::atomic<void (*)(int)> qore_dbg_unix_connect_before_check{nullptr};
std::atomic<void (*)()> qore_dbg_unix_connect_before_connected{nullptr};
std::atomic<void (*)()> qore_dbg_unix_connect_after_connected{nullptr};

//! Calls the hook that a test sets to run right before a connection gives the socket a descriptor
static void qore_socket_dbg_before_adopt(int where) {
    if (void (*hook)(int) = qore_dbg_connect_before_adopt.load(std::memory_order_acquire)) {
        hook(where);
    }
}
std::atomic<bool> qore_dbg_inert_socket_fails{false};
std::atomic<bool> qore_dbg_inert_dup_fails{false};
std::atomic<unsigned> qore_dbg_inert_socket_fallbacks{0};
std::atomic<void (*)(qore_socket_private*)> qore_dbg_after_pre_close_shutdown{nullptr};

QoreObject* qore_socket_dbg_new_controller_pollable(QoreSocket* s) {
    return new QoreObject(QC_ABSTRACTPOLLABLEIOOBJECTBASE, getProgram(), new QoreSocketControllerPollable(s));
}
#endif

bool SocketConnectInetHappyEyeballsPollState::releasePrimaryFd(int fd, ConnAttempt* next) {
    bool close_old = false;
#ifdef DEBUG
    qore_socket_dbg_before_adopt(3);
#endif
    if (!sock->replaceDescriptor(fd, next ? next->fd : QORE_INVALID_SOCKET, close_old, next ? &next->owned : nullptr,
            next ? &next->sock_hold : nullptr, &sock_gen, &sock_gen)) {
        // the socket was closed, or given another descriptor, since this operation gave it this one
        return false;
    }
    // the attempt that gives the descriptor up has a hold of it, so the socket leaves its close to the hold
    if (close_old) {
        qore_socket_private::closeDescriptor(fd);
    }
    if (next) {
        sock->resetCloseInterrupt();
    }
    return true;
}

void SocketConnectInetHappyEyeballsPollState::raiseConnectErrorOrClosed(ExceptionSink* xsink) {
    if (socketChanged()) {
        closeAllFds();
        qore_socket_raise_canceled("connect", xsink);
        return;
    }
    raiseConnectError(xsink);
}

bool SocketConnectInetHappyEyeballsPollState::socketChanged() const {
    uint32_t gen;
    sock->getDescriptorGeneration(gen);
    return gen != sock_gen;
}

void SocketConnectInetHappyEyeballsPollState::closeAllFds() {
    for (auto& a : active_attempts) {
        if (a.fd != QORE_INVALID_SOCKET) {
#ifdef DEBUG
            // after a winner, its losers were counted when it was assigned (assignWinner())
            if (he_state != HEBS_CONNECTED) {
                qore_dbg_he_counters.ended_in_progress[qore_dbg_he_family_idx(
                    addrs[sorted_addrs[a.addr_idx]].family)].fetch_add(1, std::memory_order_relaxed);
            }
#endif
            // Don't close the fd if the socket took it over (the socket closes it, also when it has closed it
            // already and the number can belong to another descriptor: qore#6962); the others are extra fds of the
            // operation, which an async I/O thread that has them registered closes when it has removed them
            if (!a.sock_hold) {
                assert(a.owned);
                qore_owned_descriptor_release(a.owned);
            }
            a.fd = QORE_INVALID_SOCKET;
            a.owned.reset();
            // closes the descriptor if the socket has closed it
            sock->releaseAttemptHold(a.sock_hold);
        }
    }
}

#ifndef _Q_WINDOWS
SocketConnectUnixPollState::SocketConnectUnixPollState(ExceptionSink* xsink, qore_socket_private* sock,
        const char* name, int sock_type, int protocol, QoreSandboxManager* sandbox_manager)
        : sock(sock), name(name) {
    assert(xsink);

    // close socket if already open
    qore_socket_close_private_from_controller(sock);
    // a close of the socket from now on ends the connection (qore#7156)
    sock_gen = sock->startConnectGeneration();

    addr.sun_family = AF_UNIX;
    // a path that does not fit the socket address is refused before it is checked or copied (issue #6910)
    if (qore_socket_check_unix_path(name, "SOCKET-CONNECT-ERROR", xsink)) {
        return;
    }
    strncpy(addr.sun_path, name, sizeof(addr.sun_path) - 1);
    addr.sun_path[sizeof(addr.sun_path) - 1] = '\0';

    // Check sandbox network and filesystem restrictions for the UNIX socket
    SimpleRefHolder<QoreSandboxManager> smh(qore_socket_ref_sandbox_manager(sandbox_manager));
    if (qore_socket_check_unix_sandbox(*smh, name, false, xsink)) {
        return;
    }
    // the socket file checked is the one connected to (qore#7518)
    conn_addr = addr;
    if (*smh && qore_socket_pin_unix_path(**smh, name, false, conn_addr, upin, xsink)) {
        return;
    }

    int fd = create_nonblocking_socket(AF_UNIX, sock_type, protocol);
    if (fd == QORE_SOCKET_ERROR) {
        xsink->raiseErrnoException("SOCKET-CONNECT-ERROR", errno, "error connecting to UNIX socket: '%s'", name);
        return;
    }
#ifdef DEBUG
    // a test closes the socket here, as another thread can
    if (void (*hook)() = qore_dbg_unix_connect_before_adopt.load(std::memory_order_acquire)) {
        hook();
    }
#endif
    // the socket takes the descriptor with its close lock held, and only if it was not closed since the connection
    // started (qore#7156)
    std::shared_ptr<QoreSharedDescriptor> no_owner;
    if (!sock->setDescriptorIfGeneration(sock_gen, fd, no_owner, true, nullptr, &sock_gen)) {
        qore_socket_private::closeDescriptor(fd);
        qore_socket_raise_canceled("connect", xsink);
        return;
    }
    sock->resetCloseInterrupt();

    sock->do_connect_event(AF_UNIX, (sockaddr*)&addr, name);
}

/** returns:
    - SOCK_POLLIN = wait for read and call this again
    - SOCK_POLLOUT = wait for write and call this again
    - 0 = done
    - < 1 = error (exception raised)
*/
int SocketConnectUnixPollState::continuePoll(ExceptionSink* xsink) {
    // a failed connection closes only the descriptor that it gave the socket, not one that another caller gave the
    // socket after a close (qore#7156)
    // the socket was closed since the connection gave it its descriptor (by another thread): the connection is not
    // continued (qore#7156)
    {
        uint32_t gen;
        sock->getDescriptorGeneration(gen);
        if (gen != sock_gen) {
            qore_socket_raise_canceled("connect", xsink);
            return -1;
        }
    }

    // set non-blocking
    OptionalNonBlockingHelper nbh(*sock, true, xsink);
    if (*xsink) {
        return -1;
    }

    while (true) {
        if (state == SCIPS_CONNECT) {
            int rc = doConnect(xsink);
            //printd(5, "SocketConnectUnixPollState::continuePoll() doConnect() returned %d (ex: %d)\n", rc,
            //    (int)*xsink);
            if (*xsink) {
                sock->closeIfGeneration(sock_gen);
                return -1;
            }
            if (rc) {
                // the error is taken before the close, which makes system calls of its own
                int err = sock_get_raw_error();
                sock->closeIfGeneration(sock_gen);
                qore_socket_error_intern(err, xsink, "SOCKET-CONNECT-ERROR", "error in connect()", nullptr,
                    name.c_str());
                return -1;
            }

            // connect successful; do an immediate check for a connection
            state = SCIPS_CHECK_CONNECT;
        }

        if (state == SCIPS_CHECK_CONNECT) {
            int rc = checkConnection(xsink);
            //printd(5, "SocketConnectUnixPollState::continuePoll() checkConnection() returned %d (ex: %d)\n", rc,
            //    (int)*xsink);
            if (*xsink) {
                sock->closeIfGeneration(sock_gen);
                return -1;
            }

            if (rc == 1) {
                return SOCK_POLLOUT;
            }

            if (rc < 0) {
                // the error is taken before the close, which makes system calls of its own
                int err = sock_get_raw_error();
                sock->closeIfGeneration(sock_gen);
                qore_socket_error_intern(err, xsink, "SOCKET-CONNECT-ERROR", "error in connect()", nullptr,
                    name.c_str());
                return -1;
            }
        }

        break;
    }
    return 0;
}

bool SocketConnectUnixPollState::closedSinceStart(int fd, ExceptionSink* xsink) {
    uint32_t gen;
    if (fd == QORE_INVALID_SOCKET || sock->getDescriptorGeneration(gen) != fd || gen != sock_gen) {
        qore_socket_raise_canceled("connect", xsink);
        return true;
    }
    return false;
}

int SocketConnectUnixPollState::doConnect(ExceptionSink* xsink) {
    // the descriptor is used through a hold: a close of the socket by another thread keeps its number reserved until
    // the hold is released, and the connection then fails as closed (qore#7156)
    qore_socket_private::IoUseHelper io_use(*sock);
    int fd = io_use.getDescriptor();
    if (closedSinceStart(fd, xsink)) {
        return -1;
    }
    int rc = 0;
    while (true) {
#if defined(__FreeBSD__)
        if (upin.at ? !::connectat(upin.fd, fd, (const sockaddr*)&conn_addr, sizeof(struct sockaddr_un))
                : !::connect(fd, (const sockaddr*)&conn_addr, sizeof(struct sockaddr_un))) {
            break;
        }
#elif defined(__APPLE__)
        int crc;
        if (upin.thread_cwd) {
            // a name relative to the directory held is connected to with the thread's working directory set to it
            QoreThreadCwdHelper cwd(upin.fchdir_np, upin.fd);
            crc = cwd ? ::connect(fd, (const sockaddr*)&conn_addr, sizeof(struct sockaddr_un)) : -1;
        } else {
            crc = ::connect(fd, (const sockaddr*)&conn_addr, sizeof(struct sockaddr_un));
        }
        if (!crc) {
            break;
        }
#else
        if (!::connect(fd, (const sockaddr*)&conn_addr, sizeof(struct sockaddr_un))) {
            break;
        }
#endif

        // try again if we were interrupted by a signal
        if (errno == EINTR) {
            continue;
        }

        if (errno != EINPROGRESS && errno != EAGAIN) {
            rc = -1;
        }

        break;
    }
    // a close during connect() fails the connection as closed, not with the error that the close caused
    if (closedSinceStart(fd, xsink)) {
        return -1;
    }
    return rc;
}

// returns 0 = connected, 1 = try again, -1 = error
int SocketConnectUnixPollState::checkConnection(ExceptionSink* xsink) {
    assert(!*xsink);
    assert(sock->sock);

    // The async I/O controller calls this state after writable readiness.
    // When continuePoll() reaches this immediately after EINPROGRESS, the
    // SO_ERROR / zero-byte send checks still report "try again" without
    // running a second raw poll/select wait inside the poll operation.
    // the descriptor is used through a hold: a close of the socket by another thread keeps its number reserved until
    // the hold is released, and the connection then fails as closed (qore#7156)
    {
        qore_socket_private::IoUseHelper io_use(*sock);
        int fd = io_use.getDescriptor();
        if (closedSinceStart(fd, xsink)) {
            return -1;
        }
#ifdef DEBUG
        // a test closes the socket here, as another thread can
        if (void (*hook)(int) = qore_dbg_unix_connect_before_check.load(std::memory_order_acquire)) {
            hook(fd);
        }
#endif
        int rc = qore_socket_check_connect_ready(fd);
        // a close during the check fails the connection as closed, not with the error that the close caused
        if (closedSinceStart(fd, xsink)) {
            return -1;
        }
        if (rc) {
            return rc;
        }
    }

#ifdef DEBUG
    // a test closes the socket here, as another thread can
    if (void (*hook)() = qore_dbg_unix_connect_before_connected.load(std::memory_order_acquire)) {
        hook();
    }
#endif
    // connected: the connection's state, destinations and connected event are set with the socket's close lock
    // held, only if the socket was not closed since the connection gave it its descriptor; otherwise the connection
    // fails as closed (qore#7156)
    std::shared_ptr<QoreConnectionDestinations> d = std::make_shared<QoreConnectionDestinations>();
    d->add(name.c_str(), reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr), QSEC_NET_UNIX, upin.canon);
    if (!sock->setUnixConnectedIfGeneration(sock_gen, addr.sun_path, std::move(d))) {
        qore_socket_raise_canceled("connect", xsink);
        return -1;
    }
#ifdef DEBUG
    // a test closes the socket here, as another thread can after the connection was made
    if (void (*hook)() = qore_dbg_unix_connect_after_connected.load(std::memory_order_acquire)) {
        hook();
    }
#endif
    return 0;
}
#endif

SocketConnectSslPollState::SocketConnectSslPollState(ExceptionSink* xsink, qore_socket_private* sock,
        QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey, bool use_alpn) : pending_ssl(sock, false) {
    assert(sock->sock);
    assert(!sock->ssl);
    SSLSocketHelperHelper sshh(sock, true);
    // Arm scoped pending-handshake ownership immediately after publishing sock->ssl so any subsequent
    // error or C++ exception unwind (e.g. std::bad_alloc in do_start_ssl_event() or setAlpnProtocols())
    // clears sock->ssl and releases the reference (qore#8305).
    sshh.get()->ref();
    pending_ssl.arm(sshh.get());

    sock->do_start_ssl_event();
    // issue #3053: send target hostname to support SNI
    // the host that the connection is verified for (qore#8721)
    const std::string& sni_target = sock->getClientVerifyHost();
    const char* sni_target_host = sni_target.c_str();
    // the descriptor given to the TLS connection is that of the open socket, not a number released by a close
    qore_socket_private::IoUseHelper io_use(*sock);
    if (io_use.getDescriptor() == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "connectSSL", xsink);
        pending_ssl.clear();
        return;
    }
    if (sshh.get()->setClient(xsink, "connectSsl", sni_target_host, io_use.getDescriptor(), cert, pkey)) {
        pending_ssl.clear();
        return;
    }

    // Set ALPN protocols if configured (for HTTP/2 support).
    // This must match the async SSL poll setup paths.
    if (use_alpn && !sock->alpn_protocols.empty()) {
        sshh.get()->setAlpnProtocols(sock->alpn_protocols);
    }
}

SocketConnectSslPollState::~SocketConnectSslPollState() = default;

/** returns:
    - SOCK_POLLIN = wait for read and call this again
    - SOCK_POLLOUT = wait for write and call this again
    - 0 = done
    - < 1 = error (exception raised)
*/
int SocketConnectSslPollState::continuePoll(ExceptionSink* xsink) {
    int rc;
    {
        qore_socket_private::IoUseHelper io_use(*pending_ssl.getSocket());
        SSLSocketHelper* ssl = io_use.getSsl();
        if (!ssl || ssl != pending_ssl.getSsl()) {
            se_not_open("Socket", "connectSSL", xsink);
            rc = -1;
        } else {
            rc = ssl->startConnect(xsink);
        }
    }
    if (*xsink || rc < 0) {
        pending_ssl.clear();
        return rc < 0 ? rc : -1;
    }
    if (rc == 0) {
        pending_ssl.release();
    }
    return rc;
}

SocketConnectLayeredSslPollState::SocketConnectLayeredSslPollState(ExceptionSink* xsink, qore_socket_private* sock,
        QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey) : pending_ssl(sock, true) {
    assert(sock->sock);
    assert(sock->ssl);
    // the new connection takes over this reference to the connection that carries it
    qore_socket_private::SslRef outer = sock->getSsl();
    if (!outer) {
        se_not_open("Socket", "connectSSL", xsink);
        return;
    }
    qore_socket_private::SslRef inner(new SSLSocketHelper(*sock));
    // the host that the connection is verified for (qore#8721)
    const std::string& sni_target = sock->getClientVerifyHost();
    const char* sni_target_host = sni_target.c_str();
    SSLSocketHelper* outer_ssl = outer.release();
    if (inner->setLayeredClient(xsink, "connectSsl", sni_target_host, outer_ssl, cert, pkey)) {
        // the socket keeps the outer connection
        return;
    }
    if (!sock->alpn_protocols.empty()) {
        inner->setAlpnProtocols(sock->alpn_protocols);
    }
    // the new connection replaces the outer connection as the socket's connection, unless another thread closed the
    // socket meanwhile; the socket's reference to the outer connection is released, as the new connection holds one
    bool replaced;
    {
        qore_socket_private::CloseLockHelper cl(*sock);
        replaced = sock->ssl.load(std::memory_order_relaxed) == outer_ssl;
        if (replaced) {
            SSLSocketHelper* inner_ptr = inner.release();
            inner_ptr->ref();
            sock->ssl.store(inner_ptr, std::memory_order_relaxed);
            pending_ssl.arm(inner_ptr);
        }
    }
    if (!replaced) {
        se_not_open("Socket", "connectSSL", xsink);
        return;
    }
    sock->advanceTlsStateGen();
    outer_ssl->deref();
    sock->do_start_ssl_event();
}

SocketConnectLayeredSslPollState::~SocketConnectLayeredSslPollState() = default;

int SocketConnectLayeredSslPollState::continuePoll(ExceptionSink* xsink) {
    int rc;
    {
        qore_socket_private::IoUseHelper io_use(*pending_ssl.getSocket());
        SSLSocketHelper* ssl = io_use.getSsl();
        if (!ssl || ssl != pending_ssl.getSsl()) {
            se_not_open("Socket", "connectSSL", xsink);
            rc = -1;
        } else {
            rc = ssl->startConnect(xsink);
        }
    }
    if (*xsink || rc < 0) {
        pending_ssl.clear();
        return rc < 0 ? rc : -1;
    }
    if (rc == 0) {
        pending_ssl.release();
    }
    return rc;
}

bool qore_socket_errno_is_peer_close(int64 en) {
    return en == ECONNRESET || en == EPIPE
#ifdef ECONNABORTED
        || en == ECONNABORTED
#endif
        ;
}

SocketSendPollState::SocketSendPollState(ExceptionSink* xsink, qore_socket_private* sock, const char* data,
        size_t size) : sock(sock), data(data), size(size) {
}

/** returns:
    - SOCK_POLLIN = wait for read and call this again
    - SOCK_POLLOUT = wait for write and call this again
    - 0 = done
    - < 0 = error (exception raised)
*/
int SocketSendPollState::continuePoll(ExceptionSink* xsink) {
    qore_socket_private::IoUseHelper io_use(*sock);
    if (!sock->fd_nonblocking.load(std::memory_order_relaxed)) {
        sock->set_non_blocking(true, xsink);
    }
    if (*xsink) {
        return -1;
    }

    // do not allow more than max_nonblock_ops loops at a time
    unsigned loop = 0;

    while (true) {
        ssize_t rc;
        if (SSLSocketHelper* ssl = io_use.getSsl()) {
            size_t real_io = 0;
            rc = ssl->sendNonBlocking(xsink, "send", const_cast<char*>(data + sent), size - sent,
                real_io, tls_awaiting_drain);
            if (rc > 0 && !real_io && (tls_awaiting_drain || ssl->mustRetryWrite())) {
                tls_write_pending = true;
            }
            if (*xsink) {
                assert(!real_io);
                return -1;
            }
            if (real_io) {
                sent += real_io;
                if (sent == size) {
                    break;
                }
                if (rc) {
                    return rc;
                }
                // do not allow more than max_nonblock_ops loops at a time
                if (++loop >= max_nonblock_ops) {
                    return SOCK_POLLOUT;
                }
                // do another send
                continue;
            }
            return rc;
        } else {
            rc = ::send(io_use.getDescriptor(), data + sent, size - sent, 0);
            //printd(5, "SocketSendPollState::continuePoll() left: %ld rc: %ld errno: %d)\n", size - sent, rc,
            //    errno);
            if (*xsink) {
                return -1;
            }
            if (rc >= 0) {
                sent += rc;
                if (sent == size) {
                    break;
                }
                // do not allow more than max_nonblock_ops loops at a time
                if (++loop >= max_nonblock_ops) {
                    return SOCK_POLLOUT;
                }
                // do another send
                continue;
            }
            sock_get_error();
            if (errno == EINTR) {
                // do not allow more than max_nonblock_ops loops at a time
                if (++loop >= max_nonblock_ops) {
                    return SOCK_POLLOUT;
                }
                continue;
            }
            if (errno == EAGAIN
#ifdef EWOULDBLOCK
                || errno == EWOULDBLOCK
#endif
            ) {
                return SOCK_POLLOUT;
            }
            xsink->raiseErrnoException("SOCKET-SEND-ERROR", errno, "error while executing Socket::send()");
            return -1;
        }
    }
    return 0;
}

SocketAcceptPollState::SocketAcceptPollState(ExceptionSink* xsink, qore_socket_private* sock, SocketSource* source)
        : sock(sock), source(source) {
}

/** returns:
- SOCK_POLLIN = wait for read and call this again
- SOCK_POLLOUT = wait for write and call this again
- 0 = done
- < 1 = error (exception raised)
*/
int SocketAcceptPollState::continuePoll(ExceptionSink* xsink) {
    // try an accept with no timeout
    int rc = sock->accept_internal(xsink, source);
    if (*xsink) {
        return -1;
    }
    if (rc < 0) {
        return SOCK_POLLIN;
    }
    descriptor = rc;
    return 0;
}

SocketAcceptSslPollState::SocketAcceptSslPollState(ExceptionSink* xsink, qore_socket_private* sock,
        QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey) : pending_ssl(sock, false) {
    assert(sock->sock);
    assert(!sock->ssl);
    SSLSocketHelperHelper sshh(sock, true);
    sshh.get()->ref();
    pending_ssl.arm(sshh.get());

    sock->do_start_ssl_event();
    // the descriptor given to the TLS connection is that of the open socket, not a number released by a close
    qore_socket_private::IoUseHelper io_use(*sock);
    if (io_use.getDescriptor() == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "acceptSSL", xsink);
        pending_ssl.clear();
        return;
    }
    int rc;
    if ((rc = sshh.get()->setServer(xsink, "acceptSSL", io_use.getDescriptor(), cert, pkey))) {
        pending_ssl.clear();
        assert(*xsink);
        return;
    }

    // Set ALPN protocols if configured (for HTTP/2 support)
    if (!sock->alpn_protocols.empty()) {
        sshh.get()->setServerAlpnProtocols(sock->alpn_protocols);
    }
}

SocketAcceptSslPollState::~SocketAcceptSslPollState() = default;

int SocketAcceptSslPollState::continuePoll(ExceptionSink* xsink) {
    int rc;
    {
        qore_socket_private::IoUseHelper io_use(*pending_ssl.getSocket());
        SSLSocketHelper* ssl = io_use.getSsl();
        if (!ssl || ssl != pending_ssl.getSsl()) {
            se_not_open("Socket", "acceptSSL", xsink);
            rc = -1;
        } else {
            rc = ssl->startAccept(xsink);
        }
    }
    if (*xsink || rc < 0) {
        pending_ssl.clear();
        return rc < 0 ? rc : -1;
    }
    if (rc == 0) {
        pending_ssl.release();
    }
    return rc;
}

SocketShutdownSslPollState::SocketShutdownSslPollState(ExceptionSink* xsink, qore_socket_private* sock)
        : sock(sock) {
}

int SocketShutdownSslPollState::continuePoll(ExceptionSink* xsink) {
    qore_socket_private::IoUseHelper io_use(*sock);
    SSLSocketHelper* ssl = io_use.getSsl();
    if (!ssl) {
        return 0;
    }
    return ssl->startShutdown(xsink);
}

SocketShutdownPollOperation::SocketShutdownPollOperation(QoreSocketObject* sock, bool write_only)
        : SocketPollSocketOperationBase(sock), write_only(write_only) {
}

QoreHashNode* SocketShutdownPollOperation::continuePoll(ExceptionSink* xsink) {
    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);

    if (done) {
        return nullptr;
    }

    if (priv->checkValid(xsink)) {
        return nullptr;
    }

    qore_socket_private* qsp = qore_socket_private::get(*priv->socket);
    if (!write_only) {
        rc = qsp->shutdown_direct();
        done = true;
        return nullptr;
    }

    done = true;
    if (!qsp->isOpen()) {
        se_not_open("Socket", "shutdownWrite", xsink);
        return nullptr;
    }
    rc = qsp->shutdown_write_direct();
    if (rc) {
        xsink->raiseErrnoException("SOCKET-SHUTDOWN-ERROR", errno, "error shutting down the sending side of the "
            "connection");
    }
    return nullptr;
}

SocketRecvPacketPollState::SocketRecvPacketPollState(ExceptionSink* xsink, qore_socket_private* sock) : sock(sock),
        bin(new BinaryNode) {
    // first take any data in the socket buffer
    if (sock->buflen) {
        bin->append(sock->rbuf + sock->bufoffset, sock->buflen);
        sock->buflen = 0;
        sock->bufoffset = 0;
        //printd(5, "SocketRecvPacketPollState::SocketRecvPacketPollState() wrote %d bytes of memory from buffer to "
        //    "bin\n", (int)bin->size());
    }
}

/** returns:
    - SOCK_POLLIN = wait for read and call this again
    - SOCK_POLLOUT = wait for write and call this again
    - 0 = done
    - < 0 = error (exception raised)
*/
int SocketRecvPacketPollState::continuePoll(ExceptionSink* xsink) {
    size_t before = getBytesReceived();
    int rc = continuePollIntern(xsink);
    if (getBytesReceived() > before) {
        sock->markDataReceived();
    }
    return rc;
}

int SocketRecvPacketPollState::continuePollIntern(ExceptionSink* xsink) {
    if (io) {
        return 0;
    }

    qore_socket_private::IoUseHelper io_use(*sock);
    OptionalNonBlockingHelper nbh(*sock, true, xsink);
    if (*xsink) {
        return -1;
    }

    unsigned loop = 0;

    size_t realsize = getBytesReceived();

    while (true) {
        // ensure space in the binary object to write the socket data
        if (!retrying && bin->preallocate(realsize + DEFAULT_SOCKET_BUFSIZE)) {
            xsink->outOfMemory();
            return -1;
        }

        retrying = false;
        ssize_t rc;
        if (SSLSocketHelper* ssl = io_use.getSsl()) {
            size_t real_io = 0;
            rc = ssl->doNonBlockingIo(xsink, "read",
                reinterpret_cast<void*>(const_cast<char*>(reinterpret_cast<const char*>(bin->getPtr()) + realsize)),
                DEFAULT_SOCKET_BUFSIZE, SslAction::READ, real_io);
            if (*xsink) {
                assert(!real_io);
                bin->setSize(realsize);
                // if we have received data, we must return it
                if (realsize) {
                    xsink->clear();
                    io = true;
                    return 0;
                }
                return -1;
            }
            if (!rc && real_io) {
                if (real_io) {
                    realsize += real_io;
                }
                bin->setSize(realsize);
                // unconditionally done if the socket is closed
                if (!sock->isOpen()) {
                    io = true;
                    return 0;
                }
                // done if we have performed max_nonblock_ops loops
                if (++loop >= max_nonblock_ops) {
                    if (realsize) {
                        io = true;
                        return 0;
                    }
                    return SOCK_POLLIN;
                }
                // otherwise continue reading
                continue;
            }
            if (rc > 0 && ssl->mustRetryRead()) {
                retry_offset = realsize;
                retrying = true;
                return rc;
            }
            bin->setSize(realsize);
            if (realsize) {
                io = true;
                return 0;
            }
            return rc;
        } else {
            //printd(5, "SocketRecvPacketPollState::continuePoll() calling recv\n");
            rc = ::recv(io_use.getDescriptor(),
#ifdef _Q_WINDOWS
                const_cast<char*>(reinterpret_cast<const char*>(bin->getPtr()) + realsize),
#else
                reinterpret_cast<void*>(const_cast<char*>(reinterpret_cast<const char*>(bin->getPtr()) + realsize)),
#endif
                DEFAULT_SOCKET_BUFSIZE, 0);
            //printd(5, "SocketRecvPacketPollState::continuePoll() rc: %d errno: %d bin: %d)\n", rc, errno,
            //    (int)realsize);
            if (rc >= 0) {
                if (rc) {
                    realsize += rc;
                }
                bin->setSize(realsize);
                // done if we have received no data ((rc == 0) => EOF)
                if (!rc) {
                    qore_socket_close_private_from_controller(sock);
                    io = true;
                    return 0;
                }
                // done if we have done max_nonblock_ops loops
                if (++loop >= max_nonblock_ops) {
                    //printd(5, "SocketRecvPacketPollState::continuePoll() DONE bin: %d)\n", (int)bin->size());
                    io = true;
                    return 0;
                }
                // do another recv
                continue;
            }
            bin->setSize(realsize);
            sock_get_error();
            if (errno == EINTR) {
                // do not allow more than max_nonblock_ops loops at a time
                if (++loop >= max_nonblock_ops) {
                    if (realsize) {
                        //printd(5, "SocketRecvPacketPollState::continuePoll() DONE (I/O) bin: %d)\n",
                        //    (int)bin->size());
                        io = true;
                        return 0;
                    }
                    //printd(5, "SocketRecvPacketPollState::continuePoll() waiting\n");
                    return SOCK_POLLIN;
                }
                continue;
            }
            if (realsize) {
                io = true;
                return 0;
            }
            if (errno == EAGAIN
#ifdef EWOULDBLOCK
                || errno == EWOULDBLOCK
#endif
            ) {
                return SOCK_POLLIN;
            }
            xsink->raiseErrnoException("SOCKET-RECV-ERROR", errno, "error while executing Socket::recv()");
            return -1;
        }
    }
    return 0;
}

SocketRecvPollState::SocketRecvPollState(ExceptionSink* xsink, qore_socket_private* sock, size_t size) : sock(sock),
        bin(new BinaryNode), size(size) {
    // the buffer grows as the data arrives; the size to receive can come from the peer (issue 7417)
    allocated = QORE_MIN(size, MaxPrealloc);
    // the data in the socket buffer is taken first
    if (sock->buflen > allocated) {
        allocated = QORE_MIN(size, sock->buflen);
    }
    if (bin->preallocate(allocated)) {
        xsink->outOfMemory();
        return;
    }
    // first take any data in the socket buffer
    if (sock->buflen) {
        if (sock->buflen <= size) {
            // cannot fail - memory preallocated above
            bin->writeTo(0, sock->rbuf + sock->bufoffset, sock->buflen);
            received = sock->buflen;
            sock->buflen = 0;
            sock->bufoffset = 0;
        } else {
            // cannot fail - memory preallocated above
            bin->writeTo(0, sock->rbuf + sock->bufoffset, size);
            received = size;
            sock->buflen -= size;
            sock->bufoffset += size;
        }
        //printd(5, "SocketRecvPollState::SocketRecvPollState(size: %zu) wrote %d bytes of memory from buffer to "
        //    "bin (remaining %d bytes in buffer)\n", size, (int)received, sock->buflen);
    }
}

/** returns:
    - SOCK_POLLIN = wait for read and call this again
    - SOCK_POLLOUT = wait for write and call this again
    - 0 = done
    - < 0 = error (exception raised)
*/
int SocketRecvPollState::continuePoll(ExceptionSink* xsink) {
    size_t before = getBytesReceived();
    int rc = continuePollIntern(xsink);
    if (getBytesReceived() > before) {
        sock->markDataReceived();
    }
    return rc;
}

int SocketRecvPollState::grow(ExceptionSink* xsink, int fd) {
    // the buffer is doubled up to the size to receive, so that the memory follows the data received
    size_t new_size = allocated > size / 2 ? size : QORE_MAX(allocated * 2, static_cast<size_t>(4096));
    if (new_size > size) {
        new_size = size;
    }
    if (bin->preallocate(new_size)) {
        // the size to receive can come from the peer, so the read fails without ending the process; the data
        // received is lost, and the rest of it cannot be told apart from what follows it, so the connection is shut
        // down: no more data is read from it (issue 7417)
        failed = true;
        ::shutdown(fd, SHUTDOWN_ARG);
        xsink->raiseException("SOCKET-RECV-ERROR", "the memory for the data to receive could not be allocated "
            "after " QLLD " of " QLLD " bytes were received; the connection has been shut down", (int64)received,
            (int64)size);
        return -1;
    }
    allocated = new_size;
    return 0;
}

int SocketRecvPollState::continuePollIntern(ExceptionSink* xsink) {
    if (failed) {
        xsink->raiseException("SOCKET-RECV-ERROR", "the read failed, as the memory for its data could not be "
            "allocated");
        return -1;
    }
    if (received == size) {
        return 0;
    }

    qore_socket_private::IoUseHelper io_use(*sock);
    if (!sock->fd_nonblocking.load(std::memory_order_relaxed)) {
        sock->set_non_blocking(true, xsink);
    }
    if (*xsink) {
        return -1;
    }

    unsigned loop = 0;

    while (true) {
        if (received == allocated && grow(xsink, io_use.getDescriptor())) {
            return -1;
        }
        ssize_t rc;
        if (SSLSocketHelper* ssl = io_use.getSsl()) {
            size_t real_io = 0;
            rc = ssl->doNonBlockingIo(xsink, "read",
                reinterpret_cast<void*>(const_cast<char*>(reinterpret_cast<const char*>(bin->getPtr()) + received)),
                allocated - received, SslAction::READ, real_io);
            if (rc > 0) {
                retry_tls_read = ssl->mustRetryRead();
            }
            if (*xsink) {
                return -1;
            }
            if (!rc && real_io) {
                received += real_io;
                if (received == size) {
                    bin->setSize(size);
                    break;
                }
                if (++loop >= max_nonblock_ops) {
                    return SOCK_POLLIN;
                }
                // do another read
                continue;
            }
            // rc == 0 && real_io == 0 is SSL_ERROR_ZERO_RETURN / peer-initiated
            // close-notify (see SSLSocketHelper::doNonBlockingIo handling).
            // Reporting "0 = success" here would let the caller take the
            // output buffer which is only `received` bytes of valid data
            // followed by `size - received` bytes of uninitialized memory
            // preallocated by preallocate(size) — the caller has no way to
            // detect the short read.  Surface it as SOCKET-CLOSED so the H1
            // client body-read gets a real error (matching the non-SSL path
            // below).  Seen in HttpServerAsyncStreamingResponse.qtest
            // testH1ShortStream where the server streams 100 bytes + close
            // with a declared Content-Length of 10000 — the client was
            // reporting a 10000-byte body containing 9900 bytes of
            // uninitialized memory (INVALID-ENCODING on any string decode).
            if (rc == 0 && received < size) {
                xsink->raiseException("SOCKET-CLOSED",
                    "peer closed the SSL connection after " QLLD " of " QLLD
                    " bytes read", (int64)received, (int64)size);
                return -1;
            }
            return rc;
        } else {
            rc = ::recv(io_use.getDescriptor(),
#ifdef _Q_WINDOWS
                const_cast<char*>(reinterpret_cast<const char*>(bin->getPtr()) + received),
#else
                reinterpret_cast<void*>(const_cast<char*>(reinterpret_cast<const char*>(bin->getPtr()) + received)),
#endif
                allocated - received, 0);
            //printd(5, "SocketRecvPollState::continuePoll() left: %ld rc: %d errno: %d)\n", size - received, rc,
            //    errno);
            if (*xsink) {
                return -1;
            }
            if (rc == 0) {
                // EOF — peer closed the connection before we got the requested size.
                // Returning 0 here would be misinterpreted as "success, done"; returning
                // SOCK_POLLIN would spin in a tight re-poll loop (poll wakes immediately
                // on a closed fd → recv returns 0 → we'd return SOCK_POLLIN again).
                // Report SOCKET-CLOSED so the caller can surface a real error — seen
                // under load as HttpServerAsyncStreamingResponse.qtest Content-Length
                // mismatch producing FUTURE-TIMEOUT instead of SOCKET/HTTP error.
                xsink->raiseException("SOCKET-CLOSED",
                    "peer closed the connection after " QLLD " of " QLLD " bytes read",
                    (int64)received, (int64)size);
                return -1;
            }
            if (rc > 0) {
                received += rc;
                if (received == size) {
                    bin->setSize(size);
                    break;
                }
                // do not allow more than max_nonblock_ops loops at a time
                if (++loop >= max_nonblock_ops) {
                    return SOCK_POLLIN;
                }
                // do another recv
                continue;
            }
            sock_get_error();
            if (errno == EINTR) {
                // do not allow more than max_nonblock_ops loops at a time
                if (++loop >= max_nonblock_ops) {
                    return SOCK_POLLIN;
                }
                continue;
            }
            if (errno == EAGAIN
#ifdef EWOULDBLOCK
                || errno == EWOULDBLOCK
#endif
            ) {
                return SOCK_POLLIN;
            }
            xsink->raiseErrnoException("SOCKET-RECV-ERROR", errno, "error while executing Socket::recv()");
            return -1;
        }
    }
    return 0;
}

SocketRecvSomePollState::SocketRecvSomePollState(ExceptionSink* xsink, qore_socket_private* sock, size_t size)
        : sock(sock), bin(new BinaryNode), size(size) {
    if (!size) {
        io = true;
        return;
    }

    if (sock->buflen) {
        size_t read_size = QORE_MIN(sock->buflen, size);
        bin->append(sock->rbuf + sock->bufoffset, read_size);
        if (sock->buflen == read_size) {
            sock->buflen = 0;
            sock->bufoffset = 0;
        } else {
            sock->buflen -= read_size;
            sock->bufoffset += read_size;
        }
        io = true;
        return;
    }
}

/** returns:
    - SOCK_POLLIN = wait for read and call this again
    - SOCK_POLLOUT = wait for write and call this again
    - 0 = done
    - < 0 = error (exception raised)
*/
int SocketRecvSomePollState::continuePoll(ExceptionSink* xsink) {
    size_t before = getBytesReceived();
    int rc = continuePollIntern(xsink);
    if (getBytesReceived() > before) {
        sock->markDataReceived();
    }
    return rc;
}

int SocketRecvSomePollState::continuePollIntern(ExceptionSink* xsink) {
    if (io) {
        return 0;
    }

    qore_socket_private::IoUseHelper io_use(*sock);
    if (!sock->fd_nonblocking.load(std::memory_order_relaxed)) {
        sock->set_non_blocking(true, xsink);
    }
    if (*xsink) {
        return -1;
    }

    size_t read_size = QORE_MIN(size, (size_t)DEFAULT_SOCKET_BUFSIZE);
    if (!rbuf) {
        rbuf.reset(new (std::nothrow) char[read_size]);
        if (!rbuf) {
            xsink->raiseException("SOCKET-RECV-ERROR", "cannot allocate a receive buffer of %zu bytes", read_size);
            return -1;
        }
    }
    char* buf = rbuf.get();

    ssize_t rc;
    if (SSLSocketHelper* ssl = io_use.getSsl()) {
        size_t real_io = 0;
        rc = ssl->doNonBlockingIo(xsink, "read", buf, read_size, SslAction::READ, real_io);
        retry_tls_read = rc > 0 && ssl->mustRetryRead();
        if (*xsink) {
            assert(!real_io);
            return -1;
        }
        if (real_io) {
            bin->append(buf, real_io);
            io = true;
            return 0;
        }
        if (!rc && !sock->isOpen()) {
            io = true;
            return 0;
        }
        return rc;
    }

    while (true) {
        rc = ::recv(io_use.getDescriptor(), buf, read_size, 0);
        if (rc > 0) {
            bin->append(buf, rc);
            io = true;
            return 0;
        }
        if (rc == 0) {
            qore_socket_close_private_from_controller(sock);
            io = true;
            return 0;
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
            return SOCK_POLLIN;
        }
        xsink->raiseErrnoException("SOCKET-RECV-ERROR", errno, "error while executing Socket::recv()");
        return -1;
    }
}

SocketRecvUntilBytesPollState::SocketRecvUntilBytesPollState(ExceptionSink* xsink, qore_socket_private* sock,
        const char* bytes, size_t size) : sock(sock), bin(new QoreStringNode), bytes(bytes), size(size) {
    // the failure table is only kept if the pattern has a proper prefix that is also a suffix of one of its prefixes
    // (issue #6325)
    for (size_t i = 1, k = 0; i < size; ++i) {
        while (k && bytes[i] != bytes[k]) {
            k = fail[k - 1];
        }
        if (bytes[i] == bytes[k]) {
            ++k;
        }
        if (k && !fail) {
            fail.reset(new size_t[size]());
        }
        if (fail) {
            fail[i] = k;
        }
    }
    // a read until a line terminator is limited to the maximum line size of the socket, unless a reader that knows
    // better sets another limit (qore#6914)
    if ((size == 1 && bytes[0] == '\n') || (size == 2 && bytes[0] == '\r' && bytes[1] == '\n')) {
        max_size = sock->getMaxLineSize();
        limit_total = max_size;
        line_limit = true;
    }
}

/** returns:
    - SOCK_POLLIN = wait for read and call this again
    - SOCK_POLLOUT = wait for write and call this again
    - 0 = done
    - < 0 = error (exception raised)
*/
int SocketRecvUntilBytesPollState::continuePoll(ExceptionSink* xsink) {
    size_t before = getBytesReceived();
    int rc = continuePollIntern(xsink);
    if (getBytesReceived() > before) {
        sock->markDataReceived();
    }
    return rc;
}

int SocketRecvUntilBytesPollState::continuePollIntern(ExceptionSink* xsink) {
    if (matched == size) {
        return 0;
    }

    while (true) {
        char c;
        if (sock->readByteFromBuffer(c)) {
            int rc = doRecv(xsink);
            ASYNC_IO_TRACE("RecvUntilBytes: doRecv rc=%d buflen=%zd bufoffset=%zd matched=%zu/%zu ssl=%d\n",
                rc, sock->buflen, sock->bufoffset, matched, size, sock->ssl ? 1 : 0);
            if (!rc) {
                if (!sock->buflen) {
                    if (bin->empty()) {
                        se_closed("Socket", "recvUntilBytes", xsink);
                    } else {
                        xsink->raiseException("SOCKET-HTTP-ERROR", "remote end closed connection while reading "
                            "HTTP data");
                    }
                    return -1;
                }
                continue;
            }
            if (*xsink) {
                return -1;
            }
            return rc;
        }

        bin->concat(c);
        if (max_size && bin->size() > max_size) {
            // fail closed: the data received is not kept, and no more is read (qore#6867)
            if (message_limit) {
                xsink->raiseException("SOCKET-RESPONSE-TOO-LARGE", "the response received exceeds the maximum size "
                    "of %zu bytes", limit_total);
            } else if (line_limit) {
                xsink->raiseException("SOCKET-LINE-TOO-LARGE", "the line received exceeds the maximum size of %zu "
                    "bytes; the limit can be changed with Socket::setMaxLineSize()", limit_total);
            } else {
                xsink->raiseException("HTTP-HEADER-TOO-LARGE", "the HTTP %s received exceeds the maximum size of %zu "
                    "bytes; the limit can be changed with Socket::setMaxHeaderSize()",
                    limit_what ? limit_what : "header", limit_total);
            }
            bin = new QoreStringNode;
            return -1;
        }
        if (http_header_end) {
            // the end of a header section: an LF that ends an empty line, which a CR can precede; matched is 1 after
            // an LF and 2 after an LF and a CR (qore#7491)
            if (c == '\n') {
                if (matched) {
                    matched = size;
                    break;
                }
                matched = 1;
            } else if (c == '\r' && matched == 1) {
                matched = 2;
            } else {
                matched = 0;
            }
            continue;
        }
        if (c == bytes[matched]) {
            ++matched;
            if (matched == size) {
                break;
            }
        } else if (matched) {
            // a mismatch after a partial match: the match falls back to the longest prefix of the pattern that ends
            // here, and the byte is compared again, as it can start or continue a match (issue #6325)
            if (!fail) {
                // no prefix of the pattern is a suffix of another: the byte can only start a match, which cannot be
                // complete, as a pattern of one byte never has a partial match
                matched = c == bytes[0];
            } else {
                do {
                    matched = fail[matched - 1];
                } while (matched && c != bytes[matched]);
                if (c == bytes[matched]) {
                    ++matched;
                    if (matched == size) {
                        break;
                    }
                }
            }
        }
    }

    return 0;
}

int SocketRecvUntilBytesPollState::doRecv(ExceptionSink* xsink) {
    qore_socket_private::IoUseHelper io_use(*sock);
    OptionalNonBlockingHelper nbh(*sock, true, xsink);
    if (*xsink) {
        return -1;
    }

    unsigned loop = 0;

    while (true) {
        ssize_t rc;
        if (SSLSocketHelper* ssl = io_use.getSsl()) {
            size_t real_io = 0;
            rc = ssl->doNonBlockingIo(xsink, "read", sock->rbuf, DEFAULT_SOCKET_BUFSIZE, SslAction::READ,
                real_io);
            if (rc > 0) {
                retry_tls_read = ssl->mustRetryRead();
            }
            if (*xsink) {
                return -1;
            }
            if (!rc) {
                assert(!sock->bufoffset);
                sock->buflen = real_io;
            }
            if (rc == SOCK_POLLIN && !real_io) {
                if (++loop >= max_nonblock_ops) {
                    return SOCK_POLLIN;
                }
#ifdef DEBUG
                // tests hold the read here, after SSL_read() found no record, until the peer has sent its data and
                // reset or closed the connection (#6315)
                if (qore_dbg_tls_read_want_hook_t hook = qore_dbg_tls_read_want_hook.load()) {
                    hook(io_use.getDescriptor());
                }
#endif
                short revents;
                int prc = qore_socket_poll_fd_revents_now(io_use.getDescriptor(), POLLIN | POLLERR | POLLHUP, revents,
                    "SOCKET-RECV-ERROR", "socket", xsink);
                if (prc < 0) {
                    return -1;
                }
                if (!prc || !(revents & (POLLIN | POLLERR | POLLHUP))) {
                    return SOCK_POLLIN;
                }
                // data that arrived with the peer's reset or close is still in the receive buffer: SSL_read() reads
                // it, and reports the end of the connection only once nothing is left (#6315); without POLLIN, the
                // connection ended with nothing to read
                if (!(revents & POLLIN)) {
                    return 0;
                }
                continue;
            }
            assert(!rc || rc == 1 || rc == 2 || rc == 3 || rc == -1);
            return rc;
        } else {
            rc = ::recv(io_use.getDescriptor(), sock->rbuf, DEFAULT_SOCKET_BUFSIZE, 0);
            if (!rc) {
                return 0;
            }
            if (rc > 0) {
                assert(!sock->bufoffset);
                sock->buflen = rc;
                break;
            }
            sock_get_error();
            if (errno == EINTR) {
                // do not allow more than max_nonblock_ops loops at a time
                if (++loop >= max_nonblock_ops) {
                    return SOCK_POLLIN;
                }
                continue;
            }
            if (errno == EAGAIN
#ifdef EWOULDBLOCK
                || errno == EWOULDBLOCK
#endif
            ) {
                return SOCK_POLLIN;
            }
            xsink->raiseErrnoException("SOCKET-RECV-ERROR", errno, "error while executing Socket::recv()");
            return -1;
        }
    }
    return 0;
}

SocketRecvFromPollState::SocketRecvFromPollState(ExceptionSink* xsink, qore_socket_private* sock, size_t max_size)
        : sock(sock), max_size(max_size) {
    if (sock->sock == QORE_INVALID_SOCKET) {
        xsink->raiseException("SOCKET-NOT-OPEN", "socket is not open");
        return;
    }
    if (sock->stype != SOCK_DGRAM) {
        xsink->raiseException("SOCKET-RECVFROM-ERROR", "recvfrom() is only valid for UDP (SOCK_DGRAM) sockets");
        return;
    }
    bin = new BinaryNode();
    if (bin->preallocate(max_size)) {
        xsink->outOfMemory();
        return;
    }
    memset(&src_addr, 0, sizeof(src_addr));
}

// NOTE: Unlike TCP poll states that start by returning SOCK_POLLIN and do I/O on the second call,
// this may return 0 (completed) on the first call if a datagram is already available.
// This is correct because UDP recvfrom() is atomic — one call = one datagram, no partial reads.
int SocketRecvFromPollState::continuePoll(ExceptionSink* xsink) {
    if (io) {
        return 0;
    }

    qore_socket_private::IoUseHelper io_use(*sock);
    OptionalNonBlockingHelper nbh(*sock, true, xsink);
    if (*xsink) {
        return -1;
    }

    unsigned loop = 0;

    while (true) {
        src_addr_len = sizeof(src_addr);
        ssize_t rc = ::recvfrom(io_use.getDescriptor(),
#ifdef _Q_WINDOWS
            const_cast<char*>(reinterpret_cast<const char*>(bin->getPtr())),
#else
            reinterpret_cast<void*>(const_cast<char*>(reinterpret_cast<const char*>(bin->getPtr()))),
#endif
            max_size, 0, (struct sockaddr*)&src_addr, &src_addr_len);

        if (rc >= 0) {
            bin->setSize(rc);
            received = rc;
            io = true;
            buildOutput(xsink);
            return *xsink ? -1 : 0;
        }

        sock_get_error();
        if (errno == EINTR) {
            if (++loop >= max_nonblock_ops) {
                return SOCK_POLLIN;
            }
            continue;
        }
        if (errno == EAGAIN
#ifdef EWOULDBLOCK
            || errno == EWOULDBLOCK
#endif
        ) {
            return SOCK_POLLIN;
        }
        xsink->raiseErrnoException("SOCKET-RECVFROM-ERROR", errno, "error while executing recvfrom()");
        return -1;
    }
}

QoreValue SocketRecvFromPollState::takeOutput() {
    if (!output) {
        return QoreValue();
    }
    QoreHashNode* rv = output;
    output = nullptr;
    return rv;
}

void SocketRecvFromPollState::buildOutput(ExceptionSink* xsink) {
    assert(!output);
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclDatagramInfo, xsink), xsink);
    if (*xsink) {
        return;
    }

    // Set the binary data
    h->setKeyValue("data", bin.release(), xsink);

    // Extract source address info
    if (src_addr.ss_family == AF_INET || src_addr.ss_family == AF_INET6) {
        char ifname[INET6_ADDRSTRLEN];
        if (inet_ntop(src_addr.ss_family, qore_get_in_addr((struct sockaddr*)&src_addr),
                ifname, sizeof(ifname))) {
            h->setKeyValue("address", new QoreStringNode(ifname), xsink);
        }

        int port;
        if (src_addr.ss_family == AF_INET) {
            struct sockaddr_in* s = (struct sockaddr_in*)&src_addr;
            port = ntohs(s->sin_port);
        } else {
            struct sockaddr_in6* s = (struct sockaddr_in6*)&src_addr;
            port = ntohs(s->sin6_port);
        }
        h->setKeyValue("port", port, xsink);
    }

    h->setKeyValue("family", (int64)src_addr.ss_family, xsink);
    h->setKeyValue("familystr", new QoreStringNode(QoreAddrInfo::getFamilyName(src_addr.ss_family)), xsink);

    if (!*xsink) {
        output = h.release();
    }
}

SocketSendToPollState::SocketSendToPollState(ExceptionSink* xsink, qore_socket_private* sock, BinaryNode* bin,
        const struct sockaddr* dest_addr, socklen_t dest_addr_len)
        : sock(sock), bin(bin), data(reinterpret_cast<const char*>(bin->getPtr())), size(bin->size()),
        dest_addr_len(dest_addr_len) {
    if (sock->sock == QORE_INVALID_SOCKET) {
        xsink->raiseException("SOCKET-NOT-OPEN", "socket is not open");
        return;
    }
    if (sock->stype != SOCK_DGRAM) {
        xsink->raiseException("SOCKET-SENDTO-ERROR", "sendto() is only valid for UDP (SOCK_DGRAM) sockets");
        return;
    }
    memcpy(&this->dest_addr, dest_addr, dest_addr_len);
}

int SocketSendToPollState::continuePoll(ExceptionSink* xsink) {
    qore_socket_private::IoUseHelper io_use(*sock);
    OptionalNonBlockingHelper nbh(*sock, true, xsink);
    if (*xsink) {
        return -1;
    }

    unsigned loop = 0;

    while (true) {
        ssize_t rc = ::sendto(io_use.getDescriptor(), data + sent, size - sent, 0,
            (const struct sockaddr*)&dest_addr, dest_addr_len);

        if (rc >= 0) {
            sent += rc;
            if (sent == size) {
                return 0;
            }
            // For UDP, partial sends are unusual but handle them
            if (++loop >= max_nonblock_ops) {
                return SOCK_POLLOUT;
            }
            continue;
        }

        sock_get_error();
        if (errno == EINTR) {
            if (++loop >= max_nonblock_ops) {
                return SOCK_POLLOUT;
            }
            continue;
        }
        if (errno == EAGAIN
#ifdef EWOULDBLOCK
            || errno == EWOULDBLOCK
#endif
        ) {
            return SOCK_POLLOUT;
        }
        xsink->raiseErrnoException("SOCKET-SENDTO-ERROR", errno, "error while executing sendto()");
        return -1;
    }
    return 0;
}

void qore_socket_private::captureRemoteCert(X509_STORE_CTX* x509_ctx) {
    assert(x509_ctx);
    //printd(5, "qore_socket_private::captureRemoteCert() x509_ctx: %p current_sock: %p\n", x509_ctx, current_socket);
    if (!current_socket) {
        return;
    }

    X509* x509 = X509_STORE_CTX_get_current_cert(x509_ctx);
    assert(x509);
    // issue #3665: deref any current client cert before assigning
    if (current_socket->remote_cert) {
        current_socket->remote_cert->deref(nullptr);
    }
    current_socket->remote_cert = new QoreObject(QC_SSLCERTIFICATE, getProgram(),
        new QoreSSLCertificate(X509_dup(x509)));
}

QoreListNode* qore_socket_private::poll(const QoreListNode* poll_list, int timeout_ms, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclSocketPollInfo->getTypeInfo(false)), xsink);

    if (poll_list->empty()) {
        return rv.release();
    }

    SocketSyncPoll::assertNotOnIoThread("Socket", "poll", xsink);
    if (*xsink) {
        return nullptr;
    }

    struct PollEntry {
        size_t index;
        int64 events;
        QoreObject* original_obj;
        QoreObject* poll_obj;
        bool original_is_pollable;
        struct PollTarget {
            QoreObject* poll_obj;
            int events;
        };
        std::vector<PollTarget> extra_targets;
        //! false for an object that had no descriptor when the poll started (see the setup below)
        bool has_descriptor;
    };

    struct PollObjectCleanup {
        std::vector<QoreObject*> objects;

        ~PollObjectCleanup() {
            for (QoreObject* obj : objects) {
                ExceptionSink cleanup_xsink;
                obj->deref(&cleanup_xsink);
                cleanup_xsink.clear();
            }
        }
    };

    std::vector<PollEntry> entries;
    PollObjectCleanup cleanup{{}};
    int64 poll_timeout_hint_ms = -1;

    ConstListIterator li(poll_list);
    unsigned cancel_check = 0;
    while (li.next()) {
        if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "Socket::poll setup")) {
            return nullptr;
        }

        const QoreValue v = li.getValue();
        assert(QoreTypeInfo::getUniqueReturnHashDecl(v.getFullTypeInfo())->equal(hashdeclSocketPollInfo));
        const QoreHashNode* h = v.get<const QoreHashNode>();
        assert(h);
        bool found;
        int64 events = h->getKeyAsBigInt("events", found);
        QoreValue poll_timeout_value = h->getKeyValue("poll_timeout_ms");
        if (!poll_timeout_value.isNullOrNothing()) {
            int64 poll_timeout_ms = poll_timeout_value.getAsBigInt();
            if (poll_timeout_hint_ms < 0 || poll_timeout_ms < poll_timeout_hint_ms) {
                poll_timeout_hint_ms = poll_timeout_ms;
            }
        }

        // get the socket
        QoreObject* obj;
        {
            QoreValue v = h->getKeyValue("socket");
            if (v.getType() != NT_OBJECT) {
                assert(v.isNothing());
                xsink->raiseException("SOCKET-POLL-ERROR", "element %zu/%zu (starting from 1) is missing "
                    "the 'socket' value", li.index() + 1, poll_list->size());
                return nullptr;
            }
            obj = v.get<QoreObject>();
        }

        QoreObject* poll_obj = nullptr;
        // first see if the object inherits AbstractPollableIoObjectBase
        TryPrivateDataRefHolder<AbstractPollableIoObjectBase> io(obj, CID_ABSTRACTPOLLABLEIOOBJECTBASE, xsink);
        // the connection socket of a server is refused to sandboxed code (qore#7338)
        if (*io && qore_pollable_server_guard(obj, *io, xsink)) {
            return nullptr;
        }
        if (*xsink) {
            return nullptr;
        }
        // if so, get the descriptor; this is faster than executing a %Qore method
        int fd;
        if (io) {
            fd = io->getPollableDescriptor();
            poll_obj = obj;
        } else {
            fd = obj->evalMethod("getPollableDescriptor", nullptr, xsink).getAsBigInt();
            if (*xsink) {
                return nullptr;
            }
            poll_obj = new QoreObject(QC_ABSTRACTPOLLABLEIOOBJECTBASE, getProgram(),
                new QoreSocketPollListPollable(fd));
            cleanup.objects.push_back(poll_obj);
        }
        std::vector<PollEntry::PollTarget> extra_targets;
        QoreValue extra_value = h->getKeyValue("extra_fds");
        if (extra_value.getType() == NT_LIST) {
            const QoreListNode* extra_list = extra_value.get<const QoreListNode>();
            ConstListIterator extra_li(extra_list);
            while (extra_li.next()) {
                if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "Socket::poll setup")) {
                    return nullptr;
                }

                QoreValue extra_entry = extra_li.getValue();
                const QoreHashNode* extra_hash = extra_entry.get<const QoreHashNode>();
                assert(extra_hash);

                bool extra_events_found;
                int64 extra_events64 = extra_hash->getKeyAsBigInt("events", extra_events_found);
                int extra_events = extra_events_found ? static_cast<int>(extra_events64) : 0;
                if (!extra_events) {
                    extra_events = SOCK_POLLIN;
                }
                if (!(extra_events & (SOCK_POLLIN | SOCK_POLLOUT))) {
                    xsink->raiseException("SOCKET-POLL-ERROR",
                        "element %zu/%zu (starting from 1) has an invalid extra_fds[%zu].events value; "
                        "neither SOCK_POLLIN nor SOCK_POLLOUT is set",
                        li.index() + 1, poll_list->size(), extra_li.index());
                    return nullptr;
                }

                // an entry that gives a builtin pollable object is polled as the object itself; one implemented in
                // Qore is polled by the descriptor that its method returns, as for the main object above
                QoreValue extra_pollable_value = extra_hash->getKeyValue("pollable");
                if (extra_pollable_value.getType() == NT_OBJECT) {
                    QoreObject* extra_pollable = const_cast<QoreObject*>(extra_pollable_value.get<const QoreObject>());
                    if (extra_pollable->getClass()->getClass(CID_ABSTRACTPOLLABLEIOOBJECTBASE)) {
                        extra_pollable->ref();
                        cleanup.objects.push_back(extra_pollable);
                        extra_targets.push_back({extra_pollable, extra_events});
                        continue;
                    }
                    int64 pfd = extra_pollable->evalMethod("getPollableDescriptor", nullptr, xsink).getAsBigInt();
                    if (*xsink) {
                        return nullptr;
                    }
                    if (pfd < 0 || pfd > std::numeric_limits<int>::max()) {
                        // the object is not open: nothing to wait for
                        continue;
                    }
                    std::unique_ptr<QoreSocketPollListPollable> pfd_pollable(
                        new QoreSocketPollListPollable(static_cast<int>(pfd)));
                    ReferenceHolder<QoreObject> pfd_obj(new QoreObject(QC_ABSTRACTPOLLABLEIOOBJECTBASE,
                        getProgram(), pfd_pollable.get()), xsink);
                    pfd_pollable.release();
                    QoreObject* pfd_poll_obj = pfd_obj.release();
                    cleanup.objects.push_back(pfd_poll_obj);
                    extra_targets.push_back({pfd_poll_obj, extra_events});
                    continue;
                }

                bool fd_found;
                int64 fd64 = extra_hash->getKeyAsBigInt("fd", fd_found);
                if (!fd_found || fd64 < 0 || fd64 > std::numeric_limits<int>::max()) {
                    xsink->raiseException("SOCKET-POLL-ERROR",
                        "element %zu/%zu (starting from 1) has an invalid extra_fds[%zu].fd value",
                        li.index() + 1, poll_list->size(), extra_li.index());
                    return nullptr;
                }

                std::unique_ptr<QoreSocketPollListPollable> extra_pollable(
                    new QoreSocketPollListPollable(static_cast<int>(fd64)));
                ReferenceHolder<QoreObject> extra_obj(new QoreObject(QC_ABSTRACTPOLLABLEIOOBJECTBASE, getProgram(),
                    extra_pollable.get()), xsink);
                extra_pollable.release();
                QoreObject* extra_poll_obj = extra_obj.release();
                cleanup.objects.push_back(extra_poll_obj);
                extra_targets.push_back({extra_poll_obj, extra_events});
            }
        }

        if (fd < 0) {
            // an object that has no descriptor yet, such as a socket whose connection resolves the name of its host,
            // has nothing to wait for itself: the element waits for its extra descriptors and its poll timeout, as
            // the I/O controller and the event loop wait for it, and no events are reported for the object; with
            // neither, the object is closed
            if (extra_targets.empty() && poll_timeout_value.isNullOrNothing()) {
                xsink->raiseException("SOCKET-NOT-OPEN", "element %zu/%zu (starting from 1) references a " \
                    "pollable object that is not open and has no extra descriptors or poll timeout", li.index() + 1,
                    poll_list->size());
                return nullptr;
            }
            events = 0;
        } else if (!(events & (SOCK_POLLIN | SOCK_POLLOUT)) && extra_targets.empty()) {
            xsink->raiseException("SOCKET-POLL-ERROR", "element %zu/%zu (starting from 1) has an invalid " \
                "'events' value; neither SOCK_POLLIN nor SOCK_POLLOUT is set", li.index() + 1, poll_list->size());
            return nullptr;
        }

        entries.push_back({li.index(), events, obj, poll_obj, static_cast<bool>(io), std::move(extra_targets),
            fd >= 0});
    }

    std::map<size_t, int> result_events;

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

    ReferenceHolder<QoreObject> queue_obj(qore_socket_new_poll_result_queue_object(new Queue()), xsink);
    ReferenceHolder<Queue> queue(
        static_cast<Queue*>((*queue_obj)->getReferencedPrivateData(CID_QUEUE, xsink)), xsink);
    if (*xsink || !queue) {
        return nullptr;
    }

    static std::atomic<uint64_t> poll_seq{0};
    uint64_t seq = poll_seq.fetch_add(1, std::memory_order_relaxed);
    QoreStringMaker owner("Socket::poll:%" PRIu64, seq);
    std::shared_ptr<std::atomic<bool>> armed = std::make_shared<std::atomic<bool>>(false);

    auto cancel_owner = [&]() {
        ExceptionSink cleanup_xsink;
        SimpleRefHolder<QoreStringNode> owner_str(new QoreStringNode(owner.c_str()));
        ctrl->cancelByOwner(*owner_str, &cleanup_xsink);
        cleanup_xsink.clear();
    };

    size_t submitted = 0;
    cancel_check = 0;
    uint64_t target_seq = 0;
    // each readiness operation runs on the I/O thread of its socket; these are the threads to wait for
    std::set<int> submit_threads;

    auto submit_readiness_poll = [&](const PollEntry& entry, QoreObject* poll_obj, int event) -> int {
        if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "Socket::poll submit")) {
            cancel_owner();
            return -1;
        }
        // a socket deleted after its element was read (by the code of another element's object, or by another
        // thread) is closed for the poll: it is reported with SOCK_POLLERR, as a socket deleted while it is polled, and
        // is not submitted (qore#7779); one that is being deleted is closed too, as entry_closed() takes it
        if (!poll_obj->isCurrent()) [[unlikely]] {
            result_events[entry.index] |= SOCK_POLLERR;
            return 0;
        }

        ReferenceHolder<SocketPollOperationBase> poller(
            new QoreSocketPollListReadinessPollOperation(poll_obj, event, armed), xsink);
        ReferenceHolder<QoreObject> op_obj(new QoreObject(QC_SOCKETPOLLOPERATION, getProgram(), *poller), xsink);
        poller->setSelf(*op_obj);
        poller.release();
        if (!*xsink) {
            qore_poll_op_set_member(op_obj, "sock", poll_obj->objectRefSelf(), xsink);
            qore_poll_op_set_member(op_obj, "goal", new QoreStringNode("poll"), xsink);
        }
        if (*xsink) {
            cancel_owner();
            return -1;
        }

        ReferenceHolder<QoreHashNode> other(new QoreHashNode(autoTypeInfo), xsink);
        other->setKeyValue("index", static_cast<int64>(entry.index), xsink);
        other->setKeyValue("events", event, xsink);
        if (*xsink) {
            cancel_owner();
            return -1;
        }

        uint64_t target = target_seq++;
        QoreStringMaker key("Socket::poll:%" PRIu64 ":%zu:%" PRIu64 ":%d", seq, entry.index, target, event);
        ReferenceHolder<QoreHashNode> info(new QoreHashNode(hashdeclSocketPollOperationInfo, xsink), xsink);
        // a socket deleted before its operation is submitted is kept as it is: the operation sees it closed, and the
        // poll reports it with SOCK_POLLERR (qore#7779)
        qore_hash_private::setKeyValueAsStored(**info, "sock", poll_obj->objectRefSelf(), xsink);
        info->setKeyValue("spop", (*op_obj)->objectRefSelf(), xsink);
        info->setKeyValue("owner", new QoreStringNode(owner.c_str()), xsink);
        info->setKeyValue("key", new QoreStringNode(key.c_str()), xsink);
        info->setKeyValue("to", -1, xsink);
        info->setKeyValue("resultQueue", (*queue_obj)->objectRefSelf(), xsink);
        info->setKeyValue("other", other.release(), xsink);
        if (*xsink) {
            cancel_owner();
            return -1;
        }

        int thread_idx = -1;
        ReferenceHolder<QoreObject> submit_rv(ctrl->submit(*ctl_obj, info.release(), false, xsink, &thread_idx),
            xsink);
        if (*xsink) {
            // a socket deleted by another thread while its operation was submitted, which then cannot read it, is
            // closed for the poll, as above (qore#7779): only the error of the read of the deleted socket is cleared
            if (!poll_obj->isCurrent() && qore_socket_poll_is_deleted_object_error(*xsink)) {
                xsink->clear();
                result_events[entry.index] |= SOCK_POLLERR;
                return 0;
            }
            cancel_owner();
            return -1;
        }
        submit_threads.insert(thread_idx);
        ++submitted;
        return 0;
    };

    for (const PollEntry& entry : entries) {
        for (int event : {SOCK_POLLIN, SOCK_POLLOUT}) {
            if (!(entry.events & event)) {
                continue;
            }

            if (submit_readiness_poll(entry, entry.poll_obj, event)) {
                return nullptr;
            }
        }

        for (const PollEntry::PollTarget& target : entry.extra_targets) {
            for (int event : {SOCK_POLLIN, SOCK_POLLOUT}) {
                if (!(target.events & event)) {
                    continue;
                }
                if (submit_readiness_poll(entry, target.poll_obj, event)) {
                    return nullptr;
                }
            }
        }
    }

    if (submitted && !ctrl->waitForProcessing(submit_threads, 0, xsink)) {
        cancel_owner();
        xsink->raiseException("SOCKET-POLL-ERROR",
            "async I/O controller stopped before Socket::poll() operations were processed");
        return nullptr;
    }
    armed->store(true, std::memory_order_release);

    std::map<size_t, std::pair<QoreObject*, bool>> entry_objects;
    for (const PollEntry& entry : entries) {
        // an object without a descriptor when the poll started is not closed by the poll's end without one
        if (entry.has_descriptor) {
            entry_objects[entry.index] = {entry.original_obj, entry.original_is_pollable};
        }
    }

    auto entry_closed = [&](size_t index) -> bool {
        auto i = entry_objects.find(index);
        if (i == entry_objects.end()) {
            return false;
        }
        if (!i->second.second) {
            return false;
        }

        QoreObject* obj = i->second.first;
        if (!obj->isCurrent()) {
            return true;
        }

        ExceptionSink cleanup_xsink;
        AbstractPollableIoObjectBase* io = static_cast<AbstractPollableIoObjectBase*>(
            obj->getReferencedPrivateData(CID_ABSTRACTPOLLABLEIOOBJECTBASE, &cleanup_xsink));
        if (cleanup_xsink) {
            cleanup_xsink.clear();
            return true;
        }
        if (!io) {
            return false;
        }
        ReferenceHolder<AbstractPollableIoObjectBase> holder(io, &cleanup_xsink);
        return io->getPollableDescriptor() < 0;
    };

    auto consume_result = [&](const QoreHashNode* result) -> int {
        QoreValue other = result->getKeyValue("other");
        const QoreHashNode* other_hash = other.getType() == NT_HASH ? other.get<const QoreHashNode>() : nullptr;
        QoreValue ex = result->getKeyValue("ex");
        if (ex.getType() == NT_HASH) {
            const QoreHashNode* ex_hash = ex.get<const QoreHashNode>();
            if (qore_socket_exec_exception_is(*ex_hash, "SOCKET-TIMEOUT")) {
                return 0;
            }
            // a socket that is closed or deleted while it is polled is reported with SOCK_POLLERR, as when the poll is
            // canceled or times out (mark_closed_entries()): the I/O thread that waits for the socket sees the close,
            // and the socket's operation ends with its error
            if (other_hash) {
                size_t index = static_cast<size_t>(other_hash->getKeyValue("index").getAsBigInt());
                if (entry_closed(index)) {
                    result_events[index] |= SOCK_POLLERR;
                    return 0;
                }
            }
            qore_socket_raise_poll_result_exception(ex_hash, xsink);
            return -1;
        }

        if (!other_hash) {
            return 0;
        }
        size_t index = (size_t)other_hash->getKeyValue("index").getAsBigInt();
        int events = (int)other_hash->getKeyValue("events").getAsBigInt();
        QoreValue canceled = result->getKeyValue("canceled");
        if (canceled.getAsBool()) {
            if (entry_closed(index)) {
                result_events[index] |= SOCK_POLLERR;
            }
            return 0;
        }
        result_events[index] |= events;
        return 0;
    };

    auto shift_one = [&](int qtimeout) -> int {
        bool timed_out = false;
        ValueHolder result(queue->shift(xsink, qtimeout, &timed_out), xsink);
        if (*xsink) {
            return -1;
        }
        if (timed_out) {
            return 1;
        }
        if (result->getType() != NT_HASH) {
            xsink->raiseException("SOCKET-POLL-ERROR",
                "expected SocketPollResultInfo hash from async poll operation, got '%s'",
                result->getFullTypeName());
            return -1;
        }
        return consume_result(result->get<const QoreHashNode>());
    };

    auto mark_closed_entries = [&]() -> int {
        unsigned close_check = 0;
        for (const PollEntry& entry : entries) {
            if (!(close_check++ % 100) && qore_check_cancel(xsink, "Socket::poll result build")) {
                return -1;
            }
            if (entry_closed(entry.index)) {
                result_events[entry.index] = SOCK_POLLERR;
            }
        }
        return 0;
    };

    // Synchronous poll(2) snapshot of every submitted (entry/target, event) pair.
    // Closes the cancel-races-dispatch race window where one fd's readiness is
    // observed by the I/O thread's epoll cycle, dispatched, read by the worker,
    // and the worker's cancel_owner() then cancels the still-pending other op
    // before the kernel reports it ready — even when both fds were physically
    // ready when poll() was called.  poll(2) with timeout=0 is non-blocking;
    // it adds (|=) to result_events so events the async path already captured
    // are unaffected.  Any kernel-level readiness present at return time is
    // recorded — matching typical poll(2) semantics ("everything ready now").
    auto sync_readiness_snapshot = [&]() {
        struct SyncMeta {
            size_t result_index;
            int requested_event;  // SOCK_POLLIN or SOCK_POLLOUT
        };
        std::vector<struct pollfd> pollfds;
        std::vector<SyncMeta> meta;

        auto add_target = [&](QoreObject* obj, size_t index, int events_mask) {
            ExceptionSink check_xsink;
            AbstractPollableIoObjectBase* io = static_cast<AbstractPollableIoObjectBase*>(
                obj->getReferencedPrivateData(CID_ABSTRACTPOLLABLEIOOBJECTBASE, &check_xsink));
            if (check_xsink) {
                check_xsink.clear();
                return;
            }
            if (!io) {
                return;
            }
            ReferenceHolder<AbstractPollableIoObjectBase> holder(io, &check_xsink);
            int fd = io->getPollableDescriptor();
            if (fd < 0) {
                return;
            }
            for (int ev : {SOCK_POLLIN, SOCK_POLLOUT}) {
                if (!(events_mask & ev)) {
                    continue;
                }
                struct pollfd pfd;
                pfd.fd = fd;
                pfd.events = (ev == SOCK_POLLIN) ? POLLIN : POLLOUT;
                pfd.revents = 0;
                pollfds.push_back(pfd);
                meta.push_back({index, ev});
            }
        };

        for (const PollEntry& entry : entries) {
            add_target(entry.poll_obj, entry.index, static_cast<int>(entry.events));
            for (const PollEntry::PollTarget& tgt : entry.extra_targets) {
                add_target(tgt.poll_obj, entry.index, tgt.events);
            }
        }

        if (pollfds.empty()) {
            return;
        }

        unsigned loop = 0;
        int rc;
        while (true) {
            // the objects can be Files on named pipes, whose end only select(2) reports on Darwin (see
            // QorePollCompat.h)
            rc = qore_poll_compat(pollfds.data(), pollfds.size(), 0);
            if (rc >= 0) {
                break;
            }
            if (errno == EINTR && ++loop < 16) {
                continue;
            }
            // Other poll(2) errors: leave async-captured results untouched
            return;
        }
        if (rc == 0) {
            return;
        }

        for (size_t i = 0; i < pollfds.size(); ++i) {
            short re = pollfds[i].revents;
            if (!re) {
                continue;
            }
            int got = 0;
            if (re & POLLIN) got |= SOCK_POLLIN;
            if (re & POLLOUT) got |= SOCK_POLLOUT;
            if (re & (POLLERR | POLLHUP | POLLNVAL)) got |= SOCK_POLLERR;
            int matched = got & meta[i].requested_event;
            // POLLERR/HUP/NVAL are reported regardless of requested events
            if (got & SOCK_POLLERR) {
                matched |= SOCK_POLLERR;
            }
            if (matched) {
                result_events[meta[i].result_index] |= matched;
            }
        }
    };

    auto build_results = [&]() -> QoreListNode* {
        sync_readiness_snapshot();
        if (mark_closed_entries()) {
            return nullptr;
        }

        unsigned result_check = 0;
        for (const auto& [idx, events] : result_events) {
            if (!(result_check++ % 100) && qore_check_cancel(xsink, "Socket::poll result build")) {
                return nullptr;
            }
            if (!events) {
                continue;
            }
            const QoreHashNode* orig = poll_list->retrieveEntry(idx).get<const QoreHashNode>();
            QoreValue sock = orig->getKeyValue("socket");
            // a socket deleted while it is polled has no entry in the result: a deleted object is no value for the
            // type of the entry's socket member, which would refuse it (qore#7779); one that another thread is
            // deleting has none either, as it is closed for the poll (entry_closed())
            if (sock.getType() == NT_OBJECT && !sock.get<const QoreObject>()->isCurrent()) [[unlikely]] {
                continue;
            }
            ReferenceHolder<QoreHashNode> entry(new QoreHashNode(hashdeclSocketPollInfo, xsink), xsink);
            entry->setKeyValue("events", events, xsink);
            // stored as it is: another thread can delete it after the check above
            qore_hash_private::setKeyValueAsStored(**entry, "socket", sock.refSelf(), xsink);
            rv->push(entry.release(), xsink);
            if (*xsink) {
                return nullptr;
            }
        }

        return rv.release();
    };

    if (submitted) {
        int64 effective_timeout_ms = timeout_ms;
        if (poll_timeout_hint_ms >= 0
                && (effective_timeout_ms < 0 || poll_timeout_hint_ms < effective_timeout_ms)) {
            effective_timeout_ms = poll_timeout_hint_ms;
        }
        int queue_timeout = effective_timeout_ms < 0
            ? 0
            : (effective_timeout_ms == 0 ? -1 : static_cast<int>(std::min<int64>(effective_timeout_ms,
                std::numeric_limits<int>::max())));
        int rc = shift_one(queue_timeout);
        if (rc < 0) {
            cancel_owner();
            return nullptr;
        }
        if (rc > 0) {
            cancel_owner();
            while (true) {
                rc = shift_one(-1);
                if (rc < 0) {
                    return nullptr;
                }
                if (rc > 0) {
                    break;
                }
            }
            return build_results();
        }
    }

    if (!submitted) {
        // only objects without a descriptor and without extra descriptors: the poll waits for the shortest of their
        // poll timeouts, or for its own timeout if shorter, and reports nothing
        assert(poll_timeout_hint_ms >= 0);
        int64 wait_ms = timeout_ms >= 0 && timeout_ms < poll_timeout_hint_ms ? timeout_ms : poll_timeout_hint_ms;
        // the wait ends at once when the thread is cancelled or its Program is interrupted
        if (wait_ms > 0) {
            qore_cancellable_sleep(wait_ms * 1000, xsink, "Socket::poll");
            if (*xsink) {
                return nullptr;
            }
        }
        return rv.release();
    }

    cancel_owner();

    while (true) {
        int rc = shift_one(-1);
        if (rc < 0) {
            return nullptr;
        }
        if (rc > 0) {
            break;
        }
    }

    return build_results();
}

// sets a field that the event stream format sets to the value of its last line, such as the event type and the ID;
// a line without a value sets the field to an empty string
static void set_sse_key(ExceptionSink* xsink, ReferenceHolder<QoreHashNode>& rv, const char* f,
        SimpleRefHolder<QoreStringNode>& value) {
    rv->setKeyValue(f, value ? value.release() : new QoreStringNode(QCS_UTF8), xsink);
}

// appends the value of a line to the lines of a field that are joined with LF, such as the data lines; the lines are
// collected while the event is parsed, so that each line is copied once
static void append_sse_line(ExceptionSink* xsink, SimpleRefHolder<QoreStringNode>& lines,
        SimpleRefHolder<QoreStringNode>& value) {
    if (!lines) {
        lines = value ? value.release() : new QoreStringNode(QCS_UTF8);
        return;
    }
    lines->concat('\n');
    if (value) {
        lines->concat(*value, xsink);
    }
}

// returns true if the whole value consists of ASCII digits; the value is checked to its end, so a value with a NUL
// character, which is not a digit, is not cut at the NUL character
static bool sse_is_digits(const QoreString& str) {
    if (str.empty()) {
        return false;
    }
    const char* p = str.c_str();
    const char* e = p + str.size();
    return std::all_of(p, e, [](char c) { return c >= '0' && c <= '9'; });
}

// Standalone SSE event parser — reused by SseAction on the I/O thread
QoreHashNode* parseSseEvent(ExceptionSink* xsink, const QoreString& buf) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclSseMessageInfo, xsink), xsink);
    assert(!*xsink);
    // an empty buffer has no fields to parse; guard here so that the unsigned loop bound
    // below cannot underflow
    if (buf.empty()) {
        return rv.release();
    }
    SimpleRefHolder<QoreStringNode> field;
    SimpleRefHolder<QoreStringNode> value;
    // the data lines and the comment lines, each joined with LF
    SimpleRefHolder<QoreStringNode> data;
    SimpleRefHolder<QoreStringNode> comment;
    int do_value = 0;
    for (size_t i = 0, e = buf.size() - 1; i < e; ++i) {
        char c = buf[i];
        // An event stream is split into lines on CRLF, CR, or LF, and the terminator is never
        // part of the field name or value.  Servers that use CRLF are common, so treating only
        // LF as a terminator leaves a trailing CR on every field, and a stream that uses bare
        // CR is not parsed at all.
        if (c == '\r') {
            // a CRLF pair is a single line terminator
            if ((i + 1) < buf.size() && buf[i + 1] == '\n') {
                ++i;
            }
            c = '\n';
        }
        if (c == '\n') {
            if (field && !field->empty()) {
                // the fields are interpreted as the WHATWG HTML event stream format requires: the event type, the
                // ID and the retry time are set by their last valid line, and the data lines are joined with LF
                if (**field == "event") {
                    set_sse_key(xsink, rv, "event", value);
                } else if (**field == "data") {
                    // empty data lines are kept
                    append_sse_line(xsink, data, value);
                } else if (**field == "id") {
                    // an ID with a NUL character is ignored, as a client could not send it back in the
                    // Last-Event-ID header; an empty ID is kept, as it resets the last event ID
                    if (!value || !memchr(value->c_str(), '\0', value->size())) {
                        set_sse_key(xsink, rv, "id", value);
                    }
                } else if (**field == "retry") {
                    if (value && sse_is_digits(**value)) {
                        rv->setKeyValue("retry", strtoll(value->c_str(), 0, 10), xsink);
                    }
                }
                // ignore field data
                field->clear();
                // the value of a field that is ignored, or that is not kept as a string, such as the retry time,
                // is not a comment; only a line that starts with a colon is a comment
                if (value) {
                    value->clear();
                }
            } else if (value && !value->empty()) {
                append_sse_line(xsink, comment, value);
                if (value) {
                    value->clear();
                }
            }
            if (do_value) {
                do_value = 0;
            }
            continue;
        }
        if (!do_value && (c == ':')) {
            do_value = 1;
            continue;
        }
        if (do_value) {
            if (!value) {
                value = new QoreStringNode(QCS_UTF8);
            }
            // skip the first space after the colon
            if (do_value == 1) {
                do_value = 2;
                if (c == ' ') {
                    continue;
                }
            }
            value->concat(c);
            continue;
        }
        if (!field) {
            field = new QoreStringNode(QCS_UTF8);
        }
        field->concat(c);
    }

    if (data) {
        rv->setKeyValue("data", data.release(), xsink);
    }
    if (comment) {
        rv->setKeyValue("comment", comment.release(), xsink);
    }

    //QoreNodeAsStringHelper str(*rv, FMT_NORMAL, xsink);
    //printd(0, "qore_socket_private::parseServerSentEvent() %s\n", str->c_str());

    return rv.release();
}

// --- SseAction implementation ---

void SseAction::execute(QoreValue output, ExceptionSink* xsink) {
    AsyncActionLocker lg(mtx);
    // nothing is delivered after the end of the stream to an action whose stream has a single dispatch owner: its
    // consumer has read the end, so it would never read the events (qore#8527)
    assert(!dbg_stream_ended || !dbg_nothing_after_end);

    // the stream is discarded after an event exceeded the maximum size; its data counts as consumed
    if (too_large) {
        creditNow(qore_http_stream_value_body_size(output));
        output.discard(xsink);
        return;
    }

    // Extract body data from the streaming data hash.  Intermediate H2/H3
    // chunks are binary, but an H2 DATA+END_STREAM completion can pass through
    // the regular completed-response path where text/event-stream is decoded
    // to a Qore string before the action sees it.
    bool pushed = false;
    if (output.getType() == NT_HASH) {
        QoreValue body_val = output.get<QoreHashNode>()->getKeyValue("body");
        if (body_val.getType() == NT_BINARY) {
            const BinaryNode* data = body_val.get<const BinaryNode>();
            pushed = addData(static_cast<const char*>(data->getPtr()), data->size(), xsink);
        } else if (body_val.getType() == NT_STRING) {
            QoreStringValueHelper data(body_val);
            pushed = addData(data->c_str(), data->size(), xsink);
        }
    }
    output.discard(xsink);

    // an event is limited, including one that has not ended yet, so that a stream that never ends an event cannot
    // exhaust memory
    if (too_large) {
        if (queue) {
            ReferenceHolder<QoreHashNode> err_hash(new QoreHashNode(autoTypeInfo), xsink);
            err_hash->setKeyValue("err", new QoreStringNode("SSE-EVENT-TOO-LARGE"), xsink);
            QoreStringNode* desc = new QoreStringNode;
            desc->sprintf("the server-sent event exceeds the maximum event size of %lld bytes",
                static_cast<long long>(MaxEventSize));
            err_hash->setKeyValue("desc", desc, xsink);
            queue->pushAndTakeRef(err_hash.release());
            queue->pushAndTakeRef(QoreValue());  // sentinel
            pushed = true;
        }
        // the stream has ended for the consumer: its end, or an error that follows, adds no second sentinel
        ended = true;
    }

    if (pushed) {
        notify();
    }
}

bool SseAction::addData(const char* data, size_t len, ExceptionSink* xsink) {
    bool pushed = false;
    // the stream is split into events byte by byte, so that a blank line ends an event whatever the line endings
    // are, as the event stream format requires (for example a line that ends with LF, then a line that ends with
    // CRLF), and a leading byte order mark of the stream is dropped
    // the data that each event is made from is reported to the item hook, if any, with the event (issue #5820): the
    // stream's credit is granted as the application takes the event; data that makes no event is reported at once
    size_t block_start = 0;
    for (size_t i = 0; i < len; ++i) {
        if (framer.add(data[i])) {
            size_t block_bytes = pending_bytes + (i + 1 - block_start);
            pending_bytes = 0;
            // the event is complete: its data is reported with it, or at once
            closeItemLocked();
            block_start = i + 1;
            std::string event = framer.take();
            // parseSseEvent() parses the lines of the event, which end with LF
            QoreString event_text(event.c_str(), event.size(), QCS_UTF8);
            ReferenceHolder<QoreHashNode> evt(parseSseEvent(xsink, event_text), xsink);
            // a block without a field is not an event, as no field of it was kept
            if (evt && !evt->empty() && queue) {
                if (item_hook) {
                    item_hook->record(*evt, stream_hook, block_bytes);
                }
                queue->pushAndTakeRef(evt.release());
                pushed = true;
            } else {
                creditNow(block_bytes);
            }
            continue;
        }
        if (static_cast<int64>(framer.size()) > MaxEventSize) {
            too_large = true;
            framer.reset();
            // the event read so far and the rest of the data are discarded
            closeItemLocked();
            creditNow(pending_bytes + (len - block_start));
            pending_bytes = 0;
            return pushed;
        }
    }
    pending_bytes += len - block_start;
    // the event in progress can be larger than the stream's window (issue #5820)
    reportProgressLocked();
    return pushed;
}


void EventStreamAction::pushErrorLocked(const char* err, QoreStringNode* desc, ExceptionSink* xsink) {
    SimpleRefHolder<QoreStringNode> desc_holder(desc);
    failed = true;
    if (!queue) {
        return;
    }
    ReferenceHolder<QoreHashNode> err_hash(new QoreHashNode(autoTypeInfo), xsink);
    err_hash->setKeyValue("err", new QoreStringNode(err), xsink);
    err_hash->setKeyValue("desc", desc_holder.release(), xsink);
    queue->pushAndTakeRef(err_hash.release());
    queue->pushAndTakeRef(QoreValue());  // sentinel
}

void EventStreamAction::failAtLocked(size_t off, const char* err, QoreStringNode* desc, ExceptionSink* xsink) {
    // the frames decoded before the error were reported with them
    buf.erase(0, off);
    failLocked(err, desc, xsink);
}

void EventStreamAction::failLocked(const char* err, QoreStringNode* desc, ExceptionSink* xsink) {
    // the frame read so far and the rest of the data are discarded, and count as consumed
    creditPendingLocked();
    pushErrorLocked(err, desc, xsink);
}

static uint32_t qore_aws_es_u32(const unsigned char* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16)
        | (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

static uint64_t qore_aws_es_u64(const unsigned char* p) {
    return (static_cast<uint64_t>(qore_aws_es_u32(p)) << 32) | qore_aws_es_u32(p + 4);
}

static uint32_t qore_aws_es_crc32(const unsigned char* p, size_t len) {
    return static_cast<uint32_t>(crc32(0, p, static_cast<uInt>(len)));
}

int EventStreamAction::nextFrameLocked(size_t& off, bool& pushed, ExceptionSink* xsink) {
    const size_t avail = buf.size() - off;
    if (avail < PreludeSize) {
        return 0;
    }
    const unsigned char* p = reinterpret_cast<const unsigned char*>(buf.data()) + off;
    // the checks and messages of AwsEventStream::AwsEventStreamDecoder::nextFrame()
    uint32_t total_len = qore_aws_es_u32(p);
    uint32_t headers_len = qore_aws_es_u32(p + 4);
    uint32_t prelude_crc = qore_aws_es_u32(p + 8);
    if (total_len < PreludeSize + MessageCrcSize) {
        failAtLocked(off, "AWS-EVENT-STREAM-FORMAT-ERROR", new QoreStringNodeMaker("invalid total length %u (must be at "
            "least %u)", static_cast<unsigned>(total_len), static_cast<unsigned>(PreludeSize + MessageCrcSize)),
            xsink);
        return -1;
    }
    if (headers_len > total_len - PreludeSize - MessageCrcSize) {
        failAtLocked(off, "AWS-EVENT-STREAM-FORMAT-ERROR", new QoreStringNodeMaker("invalid headers length %u for total "
            "%u", static_cast<unsigned>(headers_len), static_cast<unsigned>(total_len)), xsink);
        return -1;
    }
    if (headers_len > MaxHeaders || total_len - headers_len - PreludeSize - MessageCrcSize > MaxPayload) {
        failAtLocked(off, "AWS-EVENT-STREAM-FORMAT-ERROR", new QoreStringNode("event frame exceeds protocol size limits"),
            xsink);
        return -1;
    }
    uint32_t computed = qore_aws_es_crc32(p, 8);
    if (computed != prelude_crc) {
        failAtLocked(off, "AWS-EVENT-STREAM-CRC-ERROR", new QoreStringNodeMaker("prelude CRC mismatch: expected 0x%08x "
            "got 0x%08x", static_cast<unsigned>(prelude_crc), static_cast<unsigned>(computed)), xsink);
        return -1;
    }
    if (avail < total_len) {
        return 0;
    }
    uint32_t msg_crc = qore_aws_es_u32(p + total_len - MessageCrcSize);
    computed = qore_aws_es_crc32(p, total_len - MessageCrcSize);
    if (computed != msg_crc) {
        failAtLocked(off, "AWS-EVENT-STREAM-CRC-ERROR", new QoreStringNodeMaker("message CRC mismatch: expected 0x%08x "
            "got 0x%08x", static_cast<unsigned>(msg_crc), static_cast<unsigned>(computed)), xsink);
        return -1;
    }

    // the headers: a name (u8 length), a type tag and the value of the type
    ReferenceHolder<QoreHashNode> headers(new QoreHashNode(autoTypeInfo), xsink);
    size_t hpos = PreludeSize;
    const size_t hend = PreludeSize + headers_len;
    static const unsigned char widths[] = {0, 0, 1, 2, 4, 8, 2, 2, 8, 16};
    while (hpos < hend) {
        size_t name_len = p[hpos++];
        if (!name_len || hpos + name_len >= hend) {
            failAtLocked(off, "AWS-EVENT-STREAM-FORMAT-ERROR", new QoreStringNode("header name extends past headers "
                "block"), xsink);
            return -1;
        }
        std::string name(reinterpret_cast<const char*>(p + hpos), name_len);
        if (headers->existsKey(name.c_str())) {
            failAtLocked(off, "AWS-EVENT-STREAM-FORMAT-ERROR", new QoreStringNodeMaker("duplicate event header: %s",
                name.c_str()), xsink);
            return -1;
        }
        hpos += name_len;
        unsigned type_tag = p[hpos++];
        if (type_tag >= sizeof(widths) || hpos + widths[type_tag] > hend) {
            failAtLocked(off, "AWS-EVENT-STREAM-FORMAT-ERROR", new QoreStringNode("invalid or truncated event header "
                "value"), xsink);
            return -1;
        }
        QoreValue value;
        switch (type_tag) {
            case 0:
                value = true;
                break;
            case 1:
                value = false;
                break;
            case 2:
                value = static_cast<int64>(static_cast<int8_t>(p[hpos]));
                hpos += 1;
                break;
            case 3:
                value = static_cast<int64>(static_cast<int16_t>((p[hpos] << 8) | p[hpos + 1]));
                hpos += 2;
                break;
            case 4:
                value = static_cast<int64>(static_cast<int32_t>(qore_aws_es_u32(p + hpos)));
                hpos += 4;
                break;
            case 5:
                value = static_cast<int64>(qore_aws_es_u64(p + hpos));
                hpos += 8;
                break;
            case 6:
            case 7: {
                size_t len = (static_cast<size_t>(p[hpos]) << 8) | p[hpos + 1];
                hpos += 2;
                if (hpos + len > hend) {
                    failAtLocked(off, "AWS-EVENT-STREAM-FORMAT-ERROR", new QoreStringNode(type_tag == 6
                        ? "byte-array header extends past headers block"
                        : "string header extends past headers block"), xsink);
                    return -1;
                }
                if (type_tag == 6) {
                    SimpleRefHolder<BinaryNode> b(new BinaryNode);
                    b->append(p + hpos, len);
                    value = b.release();
                } else {
                    value = new QoreStringNode(reinterpret_cast<const char*>(p + hpos), len, QCS_UTF8);
                }
                hpos += len;
                break;
            }
            case 8: {
                // milliseconds since the epoch, as a date in UTC
                int64 ms = static_cast<int64>(qore_aws_es_u64(p + hpos));
                int64 secs = ms / 1000;
                int64 rem = ms % 1000;
                if (rem < 0) {
                    --secs;
                    rem += 1000;
                }
                value = DateTimeNode::makeAbsolute(nullptr, secs, static_cast<int>(rem * 1000));
                hpos += 8;
                break;
            }
            case 9: {
                // the canonical 8-4-4-4-12 lowercase hex form
                QoreStringNode* uuid = new QoreStringNode;
                for (unsigned i = 0; i < 16; ++i) {
                    if (i == 4 || i == 6 || i == 8 || i == 10) {
                        uuid->concat('-');
                    }
                    uuid->sprintf("%02x", static_cast<unsigned>(p[hpos + i]));
                }
                value = uuid;
                hpos += 16;
                break;
            }
        }
        // a key that is new to a hash of its own (duplicates are refused above)
        headers->setKeyValue(name.c_str(), value, xsink);
        assert(!*xsink);
    }

    ReferenceHolder<QoreHashNode> frame(new QoreHashNode(autoTypeInfo), xsink);
    frame->setKeyValue("headers", headers.release(), xsink);
    SimpleRefHolder<BinaryNode> payload(new BinaryNode);
    size_t payload_len = total_len - headers_len - PreludeSize - MessageCrcSize;
    if (payload_len) {
        payload->append(p + hend, payload_len);
    }
    frame->setKeyValue("payload", payload.release(), xsink);
    // the frame is complete: its data is reported with it, or at once
    closeItemLocked();
    if (queue) {
        if (item_hook) {
            item_hook->record(*frame, stream_hook, total_len);
        }
        queue->pushAndTakeRef(frame.release());
        pushed = true;
    } else {
        creditNow(total_len);
    }
    off += total_len;
    return 1;
}

void EventStreamAction::execute(QoreValue output, ExceptionSink* xsink) {
    AsyncActionLocker lg(mtx);
    // the stream is discarded after an error; its data counts as consumed
    if (failed) {
        creditNow(qore_http_stream_value_body_size(output));
        output.discard(xsink);
        return;
    }
    // the body of the streaming data hash is binary (the content type maps to binary); a string body is taken as its
    // bytes
    bool pushed = false;
    if (output.getType() == NT_HASH) {
        QoreValue body_val = output.get<QoreHashNode>()->getKeyValue("body");
        if (body_val.getType() == NT_BINARY) {
            const BinaryNode* data = body_val.get<const BinaryNode>();
            buf.append(static_cast<const char*>(data->getPtr()), data->size());
        } else if (body_val.getType() == NT_STRING) {
            // a string value can be an inline short string (issue #7038), which has no QoreStringNode
            QoreStringValueHelper data(body_val);
            buf.append(data->c_str(), data->size());
        }
    }
    output.discard(xsink);
    // the frames are decoded from a read offset, and their bytes removed once, so that a chunk of many frames is
    // decoded in linear time
    size_t off = 0;
    while (off < buf.size()) {
        int rc = nextFrameLocked(off, pushed, xsink);
        if (rc <= 0) {
            if (rc < 0) {
                pushed = true;
            }
            break;
        }
    }
    if (!failed && off) {
        buf.erase(0, off);
    }
    // the frame in progress can be larger than the stream's window (issue #5820)
    if (!failed) {
        reportProgressLocked();
    }
    if (pushed) {
        notify();
    }
}

void EventStreamAction::complete(ExceptionSink* xsink) {
    AsyncActionLocker lg(mtx);
    // a stream that ends inside a frame is truncated, as AwsEventStreamDecoder::finish() reports it
    if (!failed && !buf.empty()) {
        size_t left = buf.size();
        failLocked("AWS-EVENT-STREAM-FORMAT-ERROR", new QoreStringNodeMaker("stream ended with %zu unconsumed frame "
            "bytes", left), xsink);
        notify();
        return;
    }
    creditPendingLocked();
    if (queue && !failed) {
        queue->pushAndTakeRef(QoreValue());
        notify();
    }
}

void qore_socket_ops::doException(int rc, const char* meth, int timeout_ms, ExceptionSink* xsink) {
    assert(xsink);
    switch (rc) {
        case 0:
            se_closed("Socket", meth, xsink);
            break;
        case QSE_RECV_ERR: // recv() error
            xsink->raiseException("SOCKET-RECV-ERROR", q_strerror(errno));
            break;
        case QSE_NOT_OPEN:
            se_not_open("Socket", meth, xsink);
            break;
        case QSE_TIMEOUT:
            se_timeout("Socket", meth, timeout_ms, xsink);
            break;
        case QSE_SSL_ERR:
            xsink->raiseException("SOCKET-SSL-ERROR", "SSL error in Socket::%s() call", meth);
            break;
        case QSE_IN_OP:
            se_in_op("Socket", meth, xsink);
            break;
        case QSE_IN_OP_THREAD:
            se_in_op_thread("Socket", meth, xsink);
            break;
        default:
            xsink->raiseException("SOCKET-ERROR", "unknown internal error code %d in Socket::%s() call", rc, meth);
            break;
    }
}

/**
    we assume the socket has already been put in a nonblock state

    returns:
    - SOCK_POLLIN = wait for read and call this again
    - SOCK_POLLOUT = wait for write and call this again
    - 0 = done
    - < 0 = error (exception raised)
*/
SSLSocketHelper* SSLSocketHelper::wireTls() {
    auto* layer = this;
    while (layer->outer) {
        layer = layer->outer;
    }
    return layer;
}

bool SSLSocketHelper::startStaging(ExceptionSink* xsink) {
    assert(!outer && !staged);
    QoreOpenSSLErrorScope err_scope;
    BIO* writer = nullptr;
    BIO* network = nullptr;
    // Only the writer-to-network direction is used. The read BIO stays connected to the socket.
    if (!BIO_new_bio_pair(&writer, MAX_STAGED_CIPHERTEXT, &network, 1)) {
        xsink->raiseException("SOCKET-SSL-ERROR", "cannot allocate the TLS record output buffer");
        return false;
    }
    BIO* transport = SSL_get_wbio(ssl);
    staged = new (std::nothrow) StagedOutput{transport, network};
    if (!staged || !BIO_up_ref(transport)) {
        delete staged;
        staged = nullptr;
        BIO_free(writer);
        BIO_free(network);
        xsink->raiseException("SOCKET-SSL-ERROR", "cannot retain the TLS record transport");
        return false;
    }
    SSL_set0_wbio(ssl, writer);
    return true;
}

void SSLSocketHelper::stopStaging() {
    assert(staged);
    SSL_set0_wbio(ssl, staged->transport);
    BIO_free(staged->network);
    delete staged;
    staged = nullptr;
}

int SSLSocketHelper::drainStaged(ExceptionSink* xsink) {
    assert(staged);
    // a TLS write that fails is reported as SOCKET-SSL-ERROR whether its ciphertext was written at once or staged
    // first, as the socket buffer was full, which depends on the timing of the peer and on the system (qore#7383)
    if (write_failed.load(std::memory_order_acquire)) {
        xsink->raiseException("SOCKET-SSL-ERROR", "the transport previously failed while sending a TLS record");
        return -1;
    }
    unsigned writes = 0;
    while (BIO_ctrl_pending(staged->network)) {
        if (writes++ == max_nonblock_ops) {
            return SOCK_POLLOUT;
        }
        char* data;
        int size = BIO_nread0(staged->network, &data);
        assert(size > 0);
        int sent;
        // true if the failure is forced by the test hook: the retry flags of the BIO are those of an earlier operation
        bool forced = false;
#ifdef DEBUG
        // test hook: the transport fails as when the peer reset the connection while ciphertext was staged (see
        // dbg_force_staged_write_failure())
        if (dbg_fail_next_drain) {
            dbg_fail_next_drain = false;
            forced = true;
            errno = EPIPE;
            sent = -1;
        } else
#endif
        sent = BIO_write(staged->transport, data, size);
        if (sent <= 0) {
            if (!forced && BIO_should_retry(staged->transport)) {
                return BIO_should_read(staged->transport) ? SOCK_POLLIN : SOCK_POLLOUT;
            }
            // the same error as a failed write of the transport without staging (SSL_ERROR_SYSCALL in
            // doNonBlockingIo()), with the errno: the socket stays open, so that what the peer sent before it closed
            // or reset the connection can be read, unless OpenSSL refuses that after a failed write that it made
            // itself (QORE_TLS_READ_AFTER_WRITE_FAILURE): the socket is then closed here too, so that a failed write
            // has the same result whether its ciphertext was staged or not (qore#8477)
            write_failed.store(true, std::memory_order_release);
            int sockerr = sock_get_error();
            ERR_clear_error();
            xsink->raiseErrnoException("SOCKET-SSL-ERROR", sockerr, "could not send a buffered TLS record");
#if !QORE_TLS_READ_AFTER_WRITE_FAILURE
            if (!qs.h2_session) {
                SSLSocketReferenceHelper ssrh(this);
                qore_socket_close_private_from_controller(&qs);
            }
#endif
            return -1;
        }
        int consumed = BIO_nread(staged->network, &data, sent);
        assert(consumed == sent);
        (void)consumed;
    }
    stopStaging();
    return 0;
}

// Distinct from completion (0), socket readiness masks, and negative socket errors.
static constexpr int TLS_IO_READY = INT_MAX;

__attribute__((noinline)) int SSLSocketHelper::resumePendingIo(ExceptionSink* xsink, const char* mname,
        SslAction action, size_t& real_io, size_t* awaiting_drain) {
    // SSL_get_error(3): retry an unfinished write before another TLS operation. A speculative
    // read that simply wants input must leave an idle client free to send its next request.
    if (retry_events && action != retry_action) {
        // A readiness probe can finish its pending peek here. No application bytes are consumed.
        if (retry_action != PEEK) {
            return retry_events;
        }
        size_t peeked = 0;
        int rc = doNonBlockingIo(xsink, mname, qs.rbuf, 1, PEEK, peeked);
        if (rc || *xsink) {
            return rc;
        }
        if (!peeked) {
            if (action == WRITE) {
                xsink->raiseException("SOCKET-CLOSED", "the peer closed the connection during the TLS readiness probe");
                return QSE_SSL_ERR;
            }
            return 0;
        }
    }
    if (awaiting_drain && (*awaiting_drain || staged || outer)) {
        auto* wire = wireTls();
        if (wire->staged) {
            int rc = wire->drainStaged(xsink);
            if (rc) {
                return rc;
            }
        }
        if (*awaiting_drain) {
            real_io = *awaiting_drain;
            *awaiting_drain = 0;
            return 0;
        }
    }
    // A raw BIO drain can still be blocked. Release a matching TLS retry only when
    // control actually reaches OpenSSL with the original arguments.
    if (retry_events) {
        retry_events = 0;
    }
    return TLS_IO_READY;
}

int SSLSocketHelper::doNonBlockingIo(ExceptionSink* xsink, const char* mname, void* buf, size_t size,
        SslAction action, size_t& real_io, size_t* awaiting_drain) {
    assert(xsink);
    assert(size);
    assert(!real_io);
#ifdef DEBUG
    // test hook: lets a test close the socket from another thread just before the call uses the connection
    if (qs.dbg_before_ssl_io_set.load(std::memory_order_acquire)) {
        if (std::function<void()> hook = qs.dbgTakeBeforeSslIo()) {
            hook();
        }
    }
#endif

#ifdef DEBUG
    bool dbg_forced_error_ssl = false;
    bool dbg_forced_want_write = false;
    bool dbg_forced_read_refused = false;
    // test hook: a write waits for the socket to be readable without writing, as while the read of a partly received
    // TLS record must be retried first (resumePendingIo()), until a read returns data (dbg_tls_write_waits_read();
    // qore#8065)
    if (action == WRITE && qs.dbg_tls_write_waits_read.load(std::memory_order_acquire)) {
        return SOCK_POLLIN;
    }
#endif
    if (retry_events || (awaiting_drain && (*awaiting_drain || staged || outer))) {
        int rc = resumePendingIo(xsink, mname, action, real_io, awaiting_drain);
        if (rc != TLS_IO_READY) {
            return rc;
        }
    }
    // Any previous write was drained above. Only a WANT_WRITE in this call can
    // stage new ciphertext before the write succeeds.
    SSLSocketHelper* staging_wire = nullptr;
    int rc;
    while (true) {
        ERR_clear_error();
        switch (action) {
            case READ:
#ifdef DEBUG
                // test hook: the read fails as OpenSSL 4.0 refuses an operation on a connection that an earlier fatal
                // error ended: SSL_ERROR_SSL without a queued reason (dbg_force_ssl_read_refused(); qore#8477)
                if (qs.dbg_force_ssl_read_refused.exchange(false)) {
                    rc = 0;
                    dbg_forced_read_refused = true;
                    break;
                }
#endif
                rc = SSL_read_ex(ssl, buf, size, &real_io);
                break;
            case WRITE:
#ifdef DEBUG
                // test hook: the write fails with a TLS protocol error while errno holds a stale peer-close error
                if (qs.dbg_force_ssl_error_ssl.exchange(false)) {
                    rc = 0;
                    dbg_forced_error_ssl = true;
                    break;
                }
                // test hook: the write finds the socket buffer full, so its ciphertext is staged, and the transport
                // then fails as when the peer reset the connection (dbg_force_staged_write_failure())
                if (awaiting_drain && qs.dbg_force_staged_write_failure.exchange(false)) {
                    rc = -1;
                    dbg_forced_want_write = true;
                    wireTls()->dbg_fail_next_drain = true;
                    break;
                }
#endif
                rc = SSL_write_ex(ssl, buf, size, &real_io);
                break;
            case PEEK:
                rc = SSL_peek_ex(ssl, buf, size, &real_io);
                break;
        }

        if (rc > 0) {
            int next_events = 0;
#ifdef DEBUG
            // the read has returned data: the writes held by dbg_tls_write_waits_read() go on (qore#8065)
            if (action == READ && real_io) {
                qs.dbg_tls_write_waits_read.store(false, std::memory_order_release);
            }
            // Test-only hook to simulate SSL partial writes that require repeated polling.  The counts are shared by
            // every thread doing SSL I/O, so they are atomic, and they are only written while the hook is in use.
            static std::atomic<int> force_count{0};
            static std::atomic<int> force_max{0};
            QoreEnvironmentValue env_holder("QORE_TEST_SSL_PARTIAL_WRITE");
            const char* env = env_holder.c_str();
            if (!env || !*env || *env == '0') {
                if (force_max.load(std::memory_order_relaxed)) {
                    force_count.store(0, std::memory_order_relaxed);
                    force_max.store(0, std::memory_order_relaxed);
                }
            } else if (action == WRITE && real_io) {
                int max = force_max.load(std::memory_order_relaxed);
                if (!max) {
                    QoreEnvironmentValue lim_holder("QORE_TEST_SSL_PARTIAL_WRITE_LIMIT");
                    const char* lim = lim_holder.c_str();
                    max = lim ? atoi(lim) : 4;
                    if (max < 1) {
                        max = 1;
                    }
                    force_max.store(max, std::memory_order_relaxed);
                }
                // the first max writes made while the hook is in use report that the socket must be polled
                int count = force_count.load(std::memory_order_relaxed);
                while (count < max && !force_count.compare_exchange_weak(count, count + 1,
                        std::memory_order_relaxed)) {
                }
                if (count < max) {
                    next_events = SOCK_POLLOUT;
                }
            }
#endif
            // SSL_write_ex success (including a partial write) identifies accepted plaintext.
            // With a staging BIO the application write completes only once its ciphertext drains.
            if (staging_wire) {
                rc = staging_wire->drainStaged(xsink);
                if (rc) {
                    *awaiting_drain = real_io;
                    real_io = 0;
                    break;
                }
            }
            rc = next_events;
            break;
        }

        int err = SSL_get_error(ssl, rc);
#ifdef DEBUG
        if (dbg_forced_want_write) {
            // the write is made again with the same arguments once the staging starts (see above)
            dbg_forced_want_write = false;
            err = SSL_ERROR_WANT_WRITE;
        }
        if (dbg_forced_read_refused) {
            err = SSL_ERROR_SSL;
            ERR_clear_error();
        }
        if (dbg_forced_error_ssl) {
            // a real TLS protocol error, as SSL_write_ex() queues it for a bad record, so the error path for a
            // queued TLS-library error runs; errno holds a stale peer-close error, which must not be taken for the
            // cause
            err = SSL_ERROR_SSL;
            ERR_raise(ERR_LIB_SSL, SSL_R_DECRYPTION_FAILED_OR_BAD_RECORD_MAC);
            errno = EPIPE;
        }
#endif

        //printd(5, "SSLSocketHelper::doNonBlockingIo() %s size: %ld action: %s err: %d\n", mname, size,
        //    get_action_method(action), err);

        if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
            if (action == WRITE && err == SSL_ERROR_WANT_WRITE) {
                auto* wire = wireTls();
                if (!wire->staged) {
                    if (!wire->startStaging(xsink)) {
                        return -1;
                    }
                    assert(awaiting_drain);
                    staging_wire = wire;
                    // No intervening TLS operation. Retry with exactly the original arguments;
                    // the remainder of the existing ciphertext record can now enter the bounded BIO.
                    continue;
                }
            }
            rc = err == SSL_ERROR_WANT_READ ? SOCK_POLLIN : SOCK_POLLOUT;
            if (action == WRITE || err == SSL_ERROR_WANT_WRITE || SSL_in_init(ssl) || SSL_has_pending(ssl)) {
                retry_events = rc;
                retry_action = action;
            }
            break;
        }
        // Every poll call holds an IoUseHelper (or SslRef). Only fatal and EOF handling can
        // close the socket and calls sslError(), which also checks this reference in Debug.
        SSLSocketReferenceHelper ssrh(this);
        if (err == SSL_ERROR_ZERO_RETURN) {
            // here we allow the remote side to disconnect and return 0 the first time just like regular recv()
            if (action != WRITE) {
                rc = 0;
            } else {
                if (!sslError(xsink, mname, "SSL_write"))
                    xsink->raiseException("SOCKET-SSL-ERROR", "error in Socket::%s(): the socket was closed by the "
                        "remote host while calling SSL_write()", mname);
                rc = QSE_SSL_ERR;
            }
            // close the local socket unconditionally
            // For HTTP/2, let the HTTP/2 layer handle connection lifecycle
            if (!qs.h2_session) {
                qore_socket_close_private_from_controller(&qs);
            }
            break;
        } else if (err == SSL_ERROR_SYSCALL) {
            // A write that fails because the peer closed or reset the connection leaves the socket open, as a plain
            // socket's does: what the peer sent before it closed - an early HTTP response, say - is still in the
            // receive buffer and can be read.  OpenSSL 3 puts no TLS alert on the connection for a failed write of
            // the transport and lets it be read; OpenSSL 4.0 refuses every operation on the connection after it, so
            // the socket is closed then, as after any other fatal error (QORE_TLS_READ_AFTER_WRITE_FAILURE,
            // qore#8477).
            bool peer_close = action == WRITE && qore_socket_errno_is_peer_close(transportErrno());
            bool keep_open = QORE_TLS_READ_AFTER_WRITE_FAILURE && peer_close;
            if (peer_close) {
                // the connection had a fatal error: no close_notify alert is sent when it is closed (see
                // sendCloseNotify())
                write_failed.store(true, std::memory_order_release);
            }
            if (!sslError(xsink, mname, get_action_method(action), action == WRITE,
                    keep_open ? SslCall::Write : SslCall::Transport)) {
                if (!rc) {
                    xsink->raiseException("SOCKET-SSL-ERROR", "error in Socket::%s(): the openssl library reported " \
                        "an EOF condition that violates the SSL protocol while calling %s()", mname,
                        get_action_method(action));
                } else if (rc == -1) {
                    xsink->raiseErrnoException("SOCKET-SSL-ERROR", sock_get_error(), "error in Socket::%s(): the " \
                        "openssl library reported an I/O error while calling %s()", mname, get_action_method(action));
                } else {
                    xsink->raiseException("SOCKET-SSL-ERROR", "error in Socket::%s(): the openssl library reported " \
                        "error code %d in %s() but the error queue is empty", mname, rc, get_action_method(action));
                }
            }
            // close the local socket, except after a write that the peer's close or reset made fail (see above)
            // For HTTP/2, let the HTTP/2 layer handle connection lifecycle
            if (!qs.h2_session && !keep_open) {
                qore_socket_close_private_from_controller(&qs);
            }
            // in case there is no exception when reading, the remote end closed the connection
            rc = *xsink ? QSE_SSL_ERR : 0;
            break;
        } else if (err == SSL_ERROR_SSL) {
            // a protocol failure: the TLS session is unusable, so the socket is closed in every case (the errno is
            // not meaningful for SSL_ERROR_SSL, which a transport failure does not produce; a failed write of the
            // transport is SSL_ERROR_SYSCALL, above)
            // must call sslError() before closing; close_internal() derefs ssl, which would
            // bring refs down to 1, violating sslError()'s assert(refs > 1) invariant
            sslError(xsink, mname, get_action_method(action), action == WRITE, SslCall::Transport);
            // the failure is always raised: an error code is never returned without an exception.  sslError() raises
            // nothing for a read with an empty error queue, which it takes for the end of the connection; OpenSSL 4.0
            // reports an operation on a connection that an earlier fatal error ended as SSL_ERROR_SSL without
            // queueing a reason (qore#8477)
            if (!*xsink) {
                xsink->raiseException("SOCKET-SSL-ERROR", "error in Socket::%s(): %s() failed with a protocol error "
                    "for which the openssl library gave no reason; the TLS connection cannot be used", mname,
                    get_action_method(action));
            }
            // For HTTP/2, let the HTTP/2 layer handle connection lifecycle
            if (!qs.h2_session) {
                qore_socket_close_private_from_controller(&qs);
            }
            rc = QSE_SSL_ERR;
            break;
        } else {
            //printd(5, "SSLSocketHelper::doNonBlockingIo(buf: %p size: %ld) rc: %d err: %d\n", buf, size, rc, err);
            // always throw an exception if an error occurs while writing
            if (!sslError(xsink, mname, get_action_method(action), action == WRITE)) {
                rc = 0;
            }
            break;
        }
    }

    //printd(5, "SSLSocketHelper::doNonBlockingIo(buf: %p size: %d action: %d) rc: %d\n", buf, size, action, rc);
    return rc;
}

DLLLOCAL OptionalNonBlockingHelper::OptionalNonBlockingHelper(qore_socket_private& s, bool n_set, ExceptionSink* xs) {
    // The socket is made non-blocking, if it is not already, and stays so on every thread: the async I/O threads
    // expect it, every operation on it handles EAGAIN, and a socket of the library is non-blocking from its creation
    // (qore_socket_cloexec_nonblock()), so this is a check of the socket's known state, without a system call
    if (n_set) {
        s.set_non_blocking(true, xs);
    }
}

int SSLSocketHelper::transportErrno() {
    // peeked, not taken: sslError() reports the queue
    unsigned long e = ERR_peek_error();
    if (e && ERR_GET_LIB(e) == ERR_LIB_SYS) {
        return ERR_GET_REASON(e);
    }
    return sock_get_error();
}

// returns true if an error was raised or the connection was closed, false if not
bool SSLSocketHelper::sslError(ExceptionSink* xsink, const char* mname, const char* func, bool always_error,
        SslCall call) {
#ifdef DEBUG
    // the caller holds a reference of its own: the socket's can be released while this runs
    assert(dbg_call_refs.load(std::memory_order_relaxed) > 0);
#endif
    assert(xsink);

    // Capture the transport error before ERR_get_error()/ERR_error_string() below can clobber
    // it; when the OpenSSL error queue turns out to be empty this is the only information there
    // is about what went wrong.
    int sockerr = sock_get_error();

    unsigned long e = ERR_get_error();
    if (!e) {
        // Nothing in the OpenSSL error queue.  For a transport call that means the failure came
        // from the transport rather than from TLS; for a setup call it means only that the TLS
        // library gave no reason.  Reported with e = 0 so handleErrorIntern() can tell this apart
        // from a real error code; it used to be reported as SSL_ERROR_ZERO_RETURN, which is a
        // value from the SSL_get_error() enum and not something ERR_get_error() can ever return.
        handleErrorIntern(xsink, 0, sockerr, mname, func, always_error, call);
        return *xsink || !qs.isOpen();
    }
    do {
        //printd(5, "SSLSocketHelper::sslError() '%s' func: '%s' always_error: %d e: %lu\n", mname, func, always_error, e);
        handleErrorIntern(xsink, e, sockerr, mname, func, always_error, call);
    } while ((e = ERR_get_error()));

    return *xsink || !qs.isOpen();
}

void SSLSocketHelper::handleErrorIntern(ExceptionSink* xsink, unsigned long e, int sockerr, const char* mname,
        const char* func, bool always_error, SslCall call) {
    if (!e && call == SslCall::Setup) {
        // A local call failed and queued nothing.  The socket is not involved: it must not be
        // closed, and the peer must not be blamed.  SSL_CTX_new() reaching here means the TLS
        // library could not be initialized — an OpenSSL configuration file that this build cannot
        // parse does exactly that when the file sets "config_diagnostics = 1" and OpenSSL loaded it
        // itself, which qore_init() prevents unless OpenSSL was in use before Qore was initialized.
        if (always_error) {
            SimpleRefHolder<QoreStringNode> errstr(new QoreStringNodeMaker("error in Socket::%s(): the %s() call "
                "failed and the TLS library gave no reason; this normally means the TLS library could not be "
                "initialized, for example because of an OpenSSL configuration file that this build cannot parse",
                mname, func));
            xsink->raiseException("SOCKET-SSL-ERROR", errstr.release());
        }
        return;
    }
    if (!e) {
        // The OpenSSL error queue was empty for a call that touches the socket, so this is a
        // transport-level failure and not a TLS protocol error.  SSL_OP_IGNORE_UNEXPECTED_EOF (set
        // in SSLSocketHelper::setup()) makes a bare TCP FIN arrive here as well, with errno 0; a
        // reset arrives with ECONNRESET.
        // NOTE: For HTTP/2 connections, don't auto-close here.  This could be a timeout or the end
        // of a read operation, not necessarily a connection close.  Let the HTTP/2 layer handle
        // connection lifecycle.
        // A write that failed because the peer closed or reset the connection (SslCall::Write) leaves the socket
        // open, so that what the peer sent before it closed can still be read; see doNonBlockingIo().
        if (!qs.h2_session && call != SslCall::Write) {
            qore_socket_close_private_from_controller(&qs);
        }
        if (always_error) {
            // Report what actually happened.  This used to print "(err: 6)", which was the
            // SSL_ERROR_ZERO_RETURN placeholder substituted for the empty error queue: it carried
            // no information at all and did not even say whether the connection had got as far as
            // a working TLS session.
            //
            // Whether the peer sent a close notification cannot be reported here: SSL_OP_IGNORE_
            // UNEXPECTED_EOF (set in SSLSocketHelper::setup()) makes OpenSSL flag a bare TCP FIN
            // as a received shutdown, so SSL_get_shutdown() cannot tell the two apart.  Where the
            // failure happened can be reported, and that is the useful part: a connection dropped
            // mid-handshake is a different problem from a session closed after it was up.
            bool in_handshake = ssl && !SSL_is_init_finished(ssl);
            SimpleRefHolder<QoreStringNode> errstr(new QoreStringNodeMaker("error in Socket::%s(): the %s() "
                "call could not be completed because the TLS/SSL connection was terminated by the remote "
                "end%s", mname, func, in_handshake ? " during the TLS handshake" : ""));
            // errno is meaningful only when the transport itself reported a failure; a plain EOF
            // leaves it at 0, so this adds ECONNRESET and friends without inventing a cause
            if (sockerr) {
                errstr->sprintf(" (last socket error %d: %s)", sockerr, strerror(sockerr));
                // the errno is the argument, as for a plain socket's SOCKET-SEND-ERROR, so that callers can tell a
                // connection the peer closed or reset from other failures without parsing the description
                xsink->raiseExceptionArg("SOCKET-SSL-ERROR", static_cast<int64>(sockerr), errstr.release());
            } else {
                xsink->raiseException("SOCKET-SSL-ERROR", errstr.release());
            }
        }
    } else {
        char buf[121];
        ERR_error_string(e, buf);
        SimpleRefHolder<QoreStringNode> errstr(new QoreStringNodeMaker("error in Socket::%s(): %s(): %s", mname,
            func, buf));
        // issue #3818: consume any ssl_err_str remaining
        if (qs.ssl_err_str) {
            errstr->concat(": ");
            qore_string_private::get(*errstr)->concat(qs.ssl_err_str);
            qs.ssl_err_str->deref();
            qs.ssl_err_str = nullptr;
        }
        // Preserve the verification result as data: callers must distinguish a refused certificate from a
        // connection dropped during the handshake without parsing OpenSSL's diagnostic text.
        if (ssl && ERR_GET_LIB(e) == ERR_LIB_SSL && ERR_GET_REASON(e) == SSL_R_CERTIFICATE_VERIFY_FAILED) {
            ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
            arg->setKeyValue("ssl_verify_error", static_cast<int64>(SSL_get_verify_result(ssl)), xsink);
            xsink->raiseExceptionArg("SOCKET-SSL-ERROR", arg.release(), errstr.release());
        } else if (ERR_GET_LIB(e) == ERR_LIB_SYS) {
            // a system call failed under OpenSSL - the transport write or read - and the reason is its errno: it is
            // the argument, as for a plain socket's SOCKET-SEND-ERROR
            xsink->raiseExceptionArg("SOCKET-SSL-ERROR", static_cast<int64>(ERR_GET_REASON(e)), errstr.release());
        } else {
            xsink->raiseException("SOCKET-SSL-ERROR", errstr.release());
        }
        // There used to be a connection-reset close here, guarded by
        // "e == SSL_ERROR_SYSCALL && sock_get_error() == ECONNRESET".  It could never run: `e` is
        // a packed ERR_get_error() code in this branch while SSL_ERROR_SYSCALL (5) belongs to the
        // SSL_get_error() enum, and a packed ERR code is never 5.  It is not resurrected here:
        // closing the socket is the caller's decision (doNonBlockingIo() closes it, except after a
        // write that the peer's close or reset made fail).  A failed transport call either leaves
        // the OpenSSL error queue empty, handled above, or queues an ERR_LIB_SYS entry carrying
        // its errno (OpenSSL 3), reported above with the errno as the argument; any other entry is
        // a real protocol error, so an errno left over from an earlier call says nothing about it.
        (void)sockerr;
    }
}

PrivateQoreSocketTimeoutHelper::PrivateQoreSocketTimeoutHelper(qore_socket_private* s, const char* o)
        : PrivateQoreSocketTimeoutBase(s && s->tl_warning_us.load(std::memory_order_relaxed) ? s : nullptr), op(o) {
}

PrivateQoreSocketTimeoutHelper::~PrivateQoreSocketTimeoutHelper() {
    if (!sock)
        return;

    int64 dt = q_get_monotonic_us() - start;
    if (dt >= sock->tl_warning_us.load(std::memory_order_relaxed)) {
        sock->doTimeoutWarning(op, dt);
    }
}

PrivateQoreSocketThroughputHelper::PrivateQoreSocketThroughputHelper(qore_socket_private* s, bool snd)
        : PrivateQoreSocketTimeoutBase(s), send(snd) {
}

PrivateQoreSocketThroughputHelper::~PrivateQoreSocketThroughputHelper() {
}

void PrivateQoreSocketThroughputHelper::finalize(int64 bytes) {
    //printd(5, "PrivateQoreSocketThroughputHelper::finalize() bytes: " QLLD " us: " QLLD " (min: " QLLD ") bs: %.6f "
    //    "threshold: %.6f\n", bytes, (q_clock_getmicros() - start), sock->tp_us_min, ((double)bytes /
    //    ((double)(q_clock_getmicros() - start) / (double)1000000.0)), sock->tp_warning_bs);

    if (bytes < DEFAULT_SOCKET_MIN_THRESHOLD_BYTES) {
        return;
    }

    int64 dt = q_get_monotonic_us() - start;
    if (send) {
        sock->tp_bytes_sent.fetch_add(bytes, std::memory_order_relaxed);
        sock->tp_us_sent.fetch_add(dt, std::memory_order_relaxed);
    } else {
        sock->tp_bytes_recv.fetch_add(bytes, std::memory_order_relaxed);
        sock->tp_us_recv.fetch_add(dt, std::memory_order_relaxed);
    }

    double warning_bs = sock->tp_warning_bs.load(std::memory_order_relaxed);
    if (!warning_bs) {
        return;
    }

    // ignore if less than event time threshold
    if (dt < sock->tp_us_min.load(std::memory_order_relaxed)) {
        return;
    }

    double bs = (double)bytes / ((double)dt / (double)1000000.0);

    //printd(5, "PrivateQoreSocketThroughputHelper::finalize() bytes: " QLLD " us: " QLLD " bs: %.6f threshold: "
    //    %.6f\n", bytes, dt, bs, sock->tp_warning_bs);

    if (bs <= warning_bs) {
        sock->doThroughputWarning(send, bytes, dt, bs);
    }
}

QoreSocket::QoreSocket() : priv(new qore_socket_private) {
}

QoreSocket::QoreSocket(int n_sock, int n_sfamily, int n_stype, int n_prot, const QoreEncoding* n_enc)
        : priv(new qore_socket_private(n_sock, n_sfamily, n_stype, n_prot, n_enc)) {
}

QoreSocket::~QoreSocket() {
    priv->closeForTeardown(true);
    priv->deref();
}

int qore_socket_ops::setNoDelayImpl(QoreSocket* b, int nodelay) {
    return qore_socket_exec_setup_no_exception(b,
        new QoreSocketControllerSetupPollOperation(b,
            QoreSocketControllerSetupPollOperation::ConfigAction::SetNoDelay, nodelay),
        "setNoDelay");
}

int qore_socket_ops::getNoDelayImpl(QoreSocket* b) {
    return qore_socket_exec_setup_no_exception(const_cast<QoreSocket*>(b),
        new QoreSocketControllerSetupPollOperation(const_cast<QoreSocket*>(b),
            QoreSocketControllerSetupPollOperation::ConfigAction::GetNoDelay),
        "getNoDelay");
}

int qore_socket_ops::setUserTimeoutImpl(QoreSocket* b, int ms) {
    return qore_socket_exec_setup_no_exception(b,
        new QoreSocketControllerSetupPollOperation(b,
            QoreSocketControllerSetupPollOperation::ConfigAction::SetUserTimeout, ms),
        "setUserTimeout");
}

int qore_socket_ops::getUserTimeoutImpl(QoreSocket* b) {
    return qore_socket_exec_setup_no_exception(const_cast<QoreSocket*>(b),
        new QoreSocketControllerSetupPollOperation(const_cast<QoreSocket*>(b),
            QoreSocketControllerSetupPollOperation::ConfigAction::GetUserTimeout),
        "getUserTimeout");
}

int QoreSocket::close() {
    return qore_socket_exec_close(this);
}

int QoreSocket::shutdown() {
    return qore_socket_exec_setup_no_exception(this, new QoreSocketControllerSetupPollOperation(this), "shutdown");
}

int QoreSocket::shutdownSSL(ExceptionSink* xsink) {
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerSslShutdownPollOperation(this), -1, "shutdownSSL", "ssl-shutdown", xsink),
        xsink);
    return *xsink ? -1 : 0;
}

int QoreSocket::getDescriptorForLibrary() const {
    return priv->sock;
}

int qore_socket_ops::getDescriptorImpl(QoreSocket* b) {
    return b->priv->sock;
}

int QoreSocket::holdDescriptor(int fd, std::shared_ptr<void>& hold) const {
    std::shared_ptr<qore_socket_private::DescriptorHold> h = qore_socket_private::DescriptorHold::take(*priv, fd);
    if (!h) {
        return -1;
    }
    hold = std::move(h);
    return 0;
}

const QoreEncoding* QoreSocket::getEncoding() const {
    return priv->enc;
}

void QoreSocket::setEncoding(const QoreEncoding* id) {
    priv->enc = id;
}

bool QoreSocket::isOpen() const {
    return (bool)(priv->sock != QORE_INVALID_SOCKET);
}

const char* QoreSocket::getSSLCipherName() const {
    if (qore_on_async_io_thread()) {
        qore_socket_private::SslRef ssl = priv->getSsl();
        // the cipher names are static strings of the TLS library
        return ssl ? ssl->getCipherName() : nullptr;
    }

    ExceptionSink xsink;
    SimpleRefHolder<QoreStringNode> str(qore_socket_exec_tls_state_string(const_cast<QoreSocket*>(this),
        QoreSocketControllerTlsStatePollOperation::Action::GetCipherName, "getSSLCipherName", &xsink));
    AutoLocker al(priv->tls_state_cache_m);
    if (xsink || !str) {
        xsink.clear();
        priv->ssl_cipher_name_cache.clear();
        return nullptr;
    }
    priv->ssl_cipher_name_cache = str->c_str();
    return priv->ssl_cipher_name_cache.c_str();
}

const char* QoreSocket::getSSLCipherVersion() const {
    if (qore_on_async_io_thread()) {
        qore_socket_private::SslRef ssl = priv->getSsl();
        // the cipher versions are static strings of the TLS library
        return ssl ? ssl->getCipherVersion() : nullptr;
    }

    ExceptionSink xsink;
    SimpleRefHolder<QoreStringNode> str(qore_socket_exec_tls_state_string(const_cast<QoreSocket*>(this),
        QoreSocketControllerTlsStatePollOperation::Action::GetCipherVersion, "getSSLCipherVersion", &xsink));
    AutoLocker al(priv->tls_state_cache_m);
    if (xsink || !str) {
        xsink.clear();
        priv->ssl_cipher_version_cache.clear();
        return nullptr;
    }
    priv->ssl_cipher_version_cache = str->c_str();
    return priv->ssl_cipher_version_cache.c_str();
}

bool QoreSocket::isSecure() const {
    if (qore_on_async_io_thread()) {
        return (bool)priv->ssl;
    }

    ExceptionSink xsink;
    bool rv = qore_socket_exec_tls_state_bool(const_cast<QoreSocket*>(this),
        QoreSocketControllerTlsStatePollOperation::Action::IsSecure, "isSecure", &xsink);
    if (xsink) {
        xsink.clear();
        return false;
    }
    return rv;
}

int QoreSocket::setAlpnProtocols(const QoreListNode* protocols, ExceptionSink* xsink) {
    std::vector<std::string> proto_list;
    if (my_socket_priv::parseAlpnProtocols(protocols, proto_list, xsink)) {
        return -1;
    }

    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        priv->alpn_protocols = std::move(proto_list);
        return 0;
    }

    return qore_socket_exec_tls_state_no_output(this,
        new QoreSocketControllerTlsStatePollOperation(this, std::move(proto_list)), "setAlpnProtocols", xsink);
}

void QoreSocket::clearAlpnProtocols() {
    if (qore_on_async_io_thread()) {
        priv->alpn_protocols.clear();
        return;
    }

    ExceptionSink xsink;
    qore_socket_exec_tls_state_no_output(this,
        new QoreSocketControllerTlsStatePollOperation(this,
            QoreSocketControllerTlsStatePollOperation::Action::ClearAlpnProtocols),
        "clearAlpnProtocols", &xsink);
    if (xsink) {
        xsink.clear();
    }
}

QoreStringNode* QoreSocket::getAlpnProtocol() const {
    if (qore_on_async_io_thread()) {
        qore_socket_private::SslRef ssl = priv->getSsl();
        if (!ssl) {
            return nullptr;
        }
        std::string proto = ssl->getAlpnProtocol();
        return proto.empty() ? nullptr : new QoreStringNode(proto.c_str());
    }

    ExceptionSink xsink;
    QoreStringNode* rv = qore_socket_exec_tls_state_string(const_cast<QoreSocket*>(this),
        QoreSocketControllerTlsStatePollOperation::Action::GetAlpnProtocol, "getAlpnProtocol", &xsink);
    if (xsink) {
        xsink.clear();
        return nullptr;
    }
    return rv;
}

bool QoreSocket::isHttp2() const {
    if (qore_on_async_io_thread()) {
        qore_socket_private::SslRef ssl = priv->getSsl();
        return ssl ? ssl->isHttp2() : false;
    }

    // the protocol negotiated in a completed handshake is recorded, and is read without the TLS state and without a
    // poll operation (qore#7223); a connection without TLS has negotiated nothing
    {
        qore_socket_private::SslRef ssl = priv->getSsl();
        if (!ssl) {
            return false;
        }
        int rec = ssl->recordedHttp2();
        if (rec >= 0) {
            return rec;
        }
    }

#ifdef DEBUG
    qore_dbg_note_is_http2_poll();
#endif
    ExceptionSink xsink;
    bool rv = qore_socket_exec_tls_state_bool(const_cast<QoreSocket*>(this),
        QoreSocketControllerTlsStatePollOperation::Action::IsHttp2, "isHttp2", &xsink);
    if (xsink) {
        xsink.clear();
        return false;
    }
    return rv;
}

int32_t QoreSocket::submitHttp2PushPromise(int32_t stream_id, const char* path,
        const QoreHashNode* headers, ExceptionSink* xsink) {
    return static_cast<int32_t>(qore_socket_exec_http2_enqueue_int(this,
        new QoreSocketControllerHttp2EnqueuePollOperation(this,
            QoreSocketControllerHttp2EnqueuePollOperation::Action::PushPromise, stream_id, path, headers),
        "submitHttp2PushPromise", xsink));
}

int QoreSocket::submitHttp2Response(int32_t stream_id, int status_code,
        const QoreHashNode* headers, const void* body, size_t body_len,
        ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_exec_http2_enqueue_int(this,
        new QoreSocketControllerHttp2EnqueuePollOperation(this,
            QoreSocketControllerHttp2EnqueuePollOperation::Action::Response, stream_id, status_code, headers, body,
            body_len),
        "submitHttp2Response", xsink));
}

int QoreSocket::submitHttp2ConnectResponse(int32_t stream_id, int status_code,
        const QoreHashNode* headers, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_exec_http2_enqueue_int(this,
        new QoreSocketControllerHttp2EnqueuePollOperation(this,
            QoreSocketControllerHttp2EnqueuePollOperation::Action::ConnectResponse, stream_id, status_code, headers),
        "submitHttp2ConnectResponse", xsink));
}

int32_t QoreSocket::submitHttp2Request(const QoreHashNode* headers, const void* body,
        size_t body_len, ExceptionSink* xsink, bool streaming) {
    QoreSocketControllerHttp2EnqueuePollOperation* poller =
        new QoreSocketControllerHttp2EnqueuePollOperation(this, headers, body, body_len, streaming, xsink);
    if (*xsink) {
        poller->deref(xsink);
        return -1;
    }
    return static_cast<int32_t>(qore_socket_exec_http2_enqueue_int(this, poller, "submitHttp2Request", xsink));
}

//! Returns the socket's HTTP/2 session, if any
static Http2SessionPtr qore_socket_get_h2_session(QoreSocket* s) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    AutoLocker al(priv->h2_session_lock);
    return priv->h2_session;
}

//! Enqueues HTTP/2 DATA directly on the session from the async I/O execution path
/** The QoreSocket layer mirrors QoreSocketObject; see
    qore_socket_object_send_http2_stream_data_direct() in QoreSocketObject.cpp for the full
    rationale.  Only the wake helper differs (this layer identifies the socket by
    qore_socket_private pointer hash rather than by pollable object).

    @return 0 on success, -1 with an exception raised on error
*/
static int qore_socket_send_http2_stream_data_direct(QoreSocket* s, bool on_io_thread, int32_t stream_id,
        const BinaryNode* data, bool end_stream, ExceptionSink* xsink) {
    Http2SessionPtr h2 = qore_socket_get_h2_session(s);
    if (!h2) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
        return -1;
    }

    const void* ptr = data ? data->getPtr() : nullptr;
    size_t len = data ? data->size() : 0;
    int rv = h2->sendStreamData(stream_id, ptr, len, end_stream, xsink);
    if (*xsink || rv < 0) {
        return -1;
    }
    if (rv > 0) {
        xsink->raiseException("HTTP2-FLOW-CONTROL", "stream %d buffer full: data dropped", stream_id);
        return -1;
    }
    if (!on_io_thread) {
        qore_socket_wake_async_controller(qore_socket_private::get(*s));
    }
    return 0;
}

void QoreSocket::cancelHttp2Stream(int32_t stream_id, ExceptionSink* xsink) {
    // Fast path off the blocking controller facade; Http2Session::submitRstStream() is a pure,
    // mutex-protected nghttp2 enqueue with no socket I/O, so it is safe from the I/O thread and
    // from a controller-owned continuePoll worker, while the facade is not
    bool on_io_thread = qore_on_async_io_thread();
    if (on_io_thread || qore_in_async_io_continue_poll_worker()) {
        Http2SessionPtr h2 = qore_socket_get_h2_session(this);
        if (!h2) {
            xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
            return;
        }
        if (h2->submitRstStream(stream_id, NGHTTP2_CANCEL, xsink) < 0 || *xsink) {
            return;
        }
        if (!on_io_thread) {
            qore_socket_wake_async_controller(priv);
        }
        return;
    }

    qore_socket_exec_http2_enqueue_int(this,
        new QoreSocketControllerHttp2EnqueuePollOperation(this,
            QoreSocketControllerHttp2EnqueuePollOperation::Action::Cancel, stream_id),
        "cancelHttp2Stream", xsink);
}

void QoreSocket::setHttp2ConnectProtocolEnabled(bool enable) {
    priv->h2_enable_connect_protocol = enable;
}

void QoreSocket::setHttp3ConnectProtocolEnabled(bool enable) {
    priv->h3_enable_connect_protocol.store(enable, std::memory_order_release);
}

int QoreSocket::sendHttp2StreamData(int32_t stream_id, const BinaryNode* data,
        bool end_stream, ExceptionSink* xsink) {
    // see qore_socket_send_http2_stream_data_direct(); ordinary threads keep the facade
    bool on_io_thread = qore_on_async_io_thread();
    if (on_io_thread || qore_in_async_io_continue_poll_worker()) {
        return qore_socket_send_http2_stream_data_direct(this, on_io_thread, stream_id, data, end_stream,
            xsink);
    }

    return static_cast<int>(qore_socket_exec_http2_enqueue_int(this,
        new QoreSocketControllerHttp2EnqueuePollOperation(this, stream_id, data, end_stream),
        "sendHttp2StreamData", xsink));
}

int QoreSocket::sendHttp2Trailers(int32_t stream_id, const QoreHashNode* trailers,
        ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_exec_http2_enqueue_int(this,
        new QoreSocketControllerHttp2EnqueuePollOperation(this,
            QoreSocketControllerHttp2EnqueuePollOperation::Action::Trailers, stream_id, 0, trailers),
        "sendHttp2Trailers", xsink));
}

BinaryNode* QoreSocket::readHttp2StreamData(int32_t stream_id, size_t max_bytes, ExceptionSink* xsink) {
    return qore_socket_exec_http2_stream_data(this,
        new QoreSocketControllerHttp2StreamDataPollOperation(this, stream_id, max_bytes), stream_id, xsink);
}

bool QoreSocket::isHttp2StreamClosed(int32_t stream_id) const {
    ExceptionSink xsink;
    bool rv = qore_socket_exec_http2_stream_state(const_cast<QoreSocket*>(this),
        new QoreSocketControllerHttp2StreamStatePollOperation(const_cast<QoreSocket*>(this), stream_id,
            QoreSocketControllerHttp2StreamStatePollOperation::Action::Closed),
        "isHttp2StreamClosed", &xsink);
    if (xsink) {
        xsink.clear();
        return true;
    }
    return rv;
}

bool QoreSocket::isHttp2StreamRemoteClosed(int32_t stream_id) const {
    ExceptionSink xsink;
    bool rv = qore_socket_exec_http2_stream_state(const_cast<QoreSocket*>(this),
        new QoreSocketControllerHttp2StreamStatePollOperation(const_cast<QoreSocket*>(this), stream_id,
            QoreSocketControllerHttp2StreamStatePollOperation::Action::RemoteClosed),
        "isHttp2StreamRemoteClosed", &xsink);
    if (xsink) {
        xsink.clear();
        return true;
    }
    return rv;
}

int QoreSocket::waitForHttp2StreamDrain(int32_t stream_id, int timeout_ms) {
    ExceptionSink xsink;
    int rc = waitForHttp2StreamDrain(stream_id, timeout_ms, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocket::waitForHttp2StreamDrain(int32_t stream_id, int timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "waitForHttp2StreamDrain", xsink);
    if (*xsink) {
        return -1;
    }
    QoreHashNode* ex = nullptr;
    std::string owner_name("waitForHttp2StreamDrain:");
    owner_name += std::to_string(stream_id);
    ValueHolder result(qore_socket_exec_poll(this,
        new QoreSocketHttp2StreamDrainPollOperation(this, stream_id), timeout_ms,
        owner_name.c_str(), "stream-drained", xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return -1;
    }
    if (ex_holder) {
        if (qore_socket_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            return 1;
        }
        qore_socket_raise_poll_result_exception(*ex_holder, xsink);
        return -1;
    }
    return result->isNothing() ? -1 : static_cast<int>(result->getAsBigInt());
}

long QoreSocket::verifyPeerCertificate() const {
    if (qore_on_async_io_thread()) {
        qore_socket_private::SslRef ssl = priv->getSsl();
        return ssl ? ssl->verifyPeerCertificate() : -1;
    }

    ExceptionSink xsink;
    int64 rv = qore_socket_exec_tls_state_int(const_cast<QoreSocket*>(this),
        QoreSocketControllerTlsStatePollOperation::Action::VerifyPeerCertificate, "verifyPeerCertificate", &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return static_cast<long>(rv);
}

// hardcoded to SOCK_STREAM (tcp only)
int QoreSocket::connectINET(const char* host, int prt, int timeout_ms, ExceptionSink* xsink) {
    QoreString service;
    service.sprintf("%d", prt);

    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerConnectPollOperation(this, host, service.c_str(), AF_UNSPEC, SOCK_STREAM, 0),
        timeout_ms, "connectINET", "connected", xsink), xsink);
    return *xsink ? -1 : 0;
}

int QoreSocket::connectINET(const char* host, int prt, ExceptionSink* xsink) {
    QoreString service;
    service.sprintf("%d", prt);

    return connectINET(host, prt, -1, xsink);
}

int QoreSocket::connectINET2(const char* name, const char* service, int family, int socktype, int protocol,
        int timeout_ms, ExceptionSink* xsink) {
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerConnectPollOperation(this, name, service, family, socktype, protocol),
        timeout_ms, "connectINET2", "connected", xsink), xsink);
    return *xsink ? -1 : 0;
}

int QoreSocket::connectUNIX(const char* p, ExceptionSink* xsink) {
    return connectUNIX(p, SOCK_STREAM, 0, xsink);
}

int QoreSocket::connectUNIX(const char* p, int sock_type, int protocol, ExceptionSink* xsink) {
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerConnectPollOperation(this, p, sock_type, protocol),
        -1, "connectUNIX", "connected", xsink), xsink);
    return *xsink ? -1 : 0;
}

// currently hardcoded to SOCK_STREAM (tcp-only)
// starts a connection to a remote socket
// for AF_INET sockets:
// * QoreSocket::startConnect("hostname:<port_number>");
// for AF_UNIX sockets:
// * QoreSocket::startConnect("filename");
AbstractPollState* QoreSocket::startConnect(ExceptionSink* xsink, const char* name) {
    const char* p;

    if ((p = strrchr(name, ':'))) {
        QoreString host(name, p - name);
        QoreString service(p + 1);
        // if the address is an ipv6 address like: [<addr>], then connect as ipv6
        if (host.strlen() > 2 && host[0] == '[' && host[host.strlen() - 1] == ']') {
            host.terminate(host.strlen() - 1);
            //printd(5, "QoreSocket::connect(%s, %s) [ipv6]\n", host.c_str() + 1, service.c_str());
            // Explicit IPv6 bracket notation — single family, no racing needed
            return new SocketConnectInetHappyEyeballsPollState(xsink, priv, host.c_str() + 1, service.c_str(),
                AF_INET6);
        }
        return new SocketConnectInetHappyEyeballsPollState(xsink, priv, host.c_str(), service.c_str());
    }

    // otherwise assume it's a file name for a UNIX domain socket
#ifndef _Q_WINDOWS
    return new SocketConnectUnixPollState(xsink, priv, name);
#else
    missing_function_error("Socket::startConnect(<UNIX socket file>)", "UNIX_FILEMGT", xsink);
    return nullptr;
#endif
}

AbstractPollState* QoreSocket::startConnectINET(ExceptionSink* xsink, const char* host, const char* service,
        int family, int socktype, int protocol) {
    return new SocketConnectInetHappyEyeballsPollState(xsink, priv, host, service, family, socktype, protocol);
}

AbstractPollState* QoreSocket::startConnectUNIX(ExceptionSink* xsink, const char* path, int socktype,
        int protocol) {
#ifndef _Q_WINDOWS
    return new SocketConnectUnixPollState(xsink, priv, path, socktype, protocol);
#else
    missing_function_error("Socket::startConnectUNIX()", "UNIX_FILEMGT", xsink);
    return nullptr;
#endif
}

AbstractPollState* QoreSocket::startSslConnect(ExceptionSink* xsink, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey) {
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startSslConnect", xsink);
        return nullptr;
    }
    if (priv->ssl) {
        se_ssl_already_established("Socket", "startSslConnect", xsink);
        return nullptr;
    }
    return new SocketConnectSslPollState(xsink, priv, cert, pkey);
}

AbstractPollState* qore_socket_ops::startProxySslConnectImpl(QoreSocket* b, ExceptionSink* xsink) {
    if (b->priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startSslConnect", xsink);
        return nullptr;
    }
    if (b->priv->ssl) {
        se_ssl_already_established("Socket", "startSslConnect", xsink);
        return nullptr;
    }
    // the client certificate and the ALPN protocols of the socket are meant for the target server
    return new SocketConnectSslPollState(xsink, b->priv, nullptr, nullptr, false);
}

AbstractPollState* qore_socket_ops::startLayeredSslConnectImpl(QoreSocket* b, ExceptionSink* xsink, QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey) {
    if (b->priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startSslConnect", xsink);
        return nullptr;
    }
    qore_socket_private::SslRef ssl = b->priv->getSsl();
    if (!ssl) {
        xsink->raiseException("SOCKET-SSL-ERROR", "Socket::startSslConnect(): a TLS connection carried by another "
            "TLS connection requires the socket to have a TLS connection");
        return nullptr;
    }
    if (ssl->isLayered()) {
        se_ssl_already_established("Socket", "startSslConnect", xsink);
        return nullptr;
    }
    std::unique_ptr<AbstractPollState> rv(new SocketConnectLayeredSslPollState(xsink, b->priv, cert, pkey));
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

AbstractPollState* QoreSocket::startSend(ExceptionSink* xsink, const char* data, size_t size) {
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startSend", xsink);
        return nullptr;
    }

    return new SocketSendPollState(xsink, priv, data, size);
}

AbstractPollState* QoreSocket::startRecv(ExceptionSink* xsink, size_t size) {
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startRecv", xsink);
        return nullptr;
    }

    return new SocketRecvPollState(xsink, priv, size);
}

AbstractPollState* QoreSocket::startRecvSome(ExceptionSink* xsink, size_t size) {
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startRecvSome", xsink);
        return nullptr;
    }

    return new SocketRecvSomePollState(xsink, priv, size);
}

AbstractPollState* QoreSocket::startRecvUntilBytes(ExceptionSink* xsink, const char* pattern, size_t size) {
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startRecvUntilBytes", xsink);
        return nullptr;
    }

    return new SocketRecvUntilBytesPollState(xsink, priv, pattern, size);
}

AbstractPollState* QoreSocket::startRecvPacket(ExceptionSink* xsink) {
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startRecvPacket", xsink);
        return nullptr;
    }

    return new SocketRecvPacketPollState(xsink, priv);
}

AbstractPollState* QoreSocket::startRecvFrom(ExceptionSink* xsink, size_t max_size) {
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startRecvFrom", xsink);
        return nullptr;
    }

    return new SocketRecvFromPollState(xsink, priv, max_size);
}

//! Starts a sendto operation without a check of the destination: for an operation that checked it with the policy
//! that it captured when it was created
static AbstractPollState* qore_socket_start_send_to_checked(QoreSocket* s, ExceptionSink* xsink, BinaryNode* bin,
        const struct sockaddr* dest_addr, socklen_t dest_addr_len) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startSendTo", xsink);
        return nullptr;
    }
    return new SocketSendToPollState(xsink, priv, bin, dest_addr, dest_addr_len);
}

AbstractPollState* QoreSocket::startSendTo(ExceptionSink* xsink, BinaryNode* bin,
        const struct sockaddr* dest_addr, socklen_t dest_addr_len) {
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startSendTo", xsink);
        return nullptr;
    }

    // the destination is checked against the network policy of the calling code, as Socket::sendTo() checks it
    // (issue #6913)
    {
        SimpleRefHolder<QoreSandboxManager> sm(qore_socket_ref_policy_sandbox_manager());
        if (sm && !sm->checkNetworkAccess(dest_addr, dest_addr_len, QSEC_NET_UDP, xsink)) {
            return nullptr;
        }
    }

    return qore_socket_start_send_to_checked(this, xsink, bin, dest_addr, dest_addr_len);
}

AbstractPollState* QoreSocket::startAccept(ExceptionSink* xsink) {
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startAccept", xsink);
        return nullptr;
    }
    return new SocketAcceptPollState(xsink, priv);
}

AbstractPollState* QoreSocket::startSslAccept(ExceptionSink* xsink, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey) {
    if (priv->sock == QORE_INVALID_SOCKET) {
        se_not_open("Socket", "startSslAccept", xsink);
        return nullptr;
    }
    if (priv->ssl) {
        se_ssl_already_established("Socket", "startSslAccept", xsink);
        return nullptr;
    }
    return new SocketAcceptSslPollState(xsink, priv, cert, pkey);
}

// currently hardcoded to SOCK_STREAM (tcp-only)
// opens and connects to a remote socket
// for AF_INET sockets:
// * QoreSocket::connect("hostname:<port_number>");
// for AF_UNIX sockets:
// * QoreSocket::connect("filename");
int QoreSocket::connect(const char* name, int timeout_ms, ExceptionSink* xsink) {
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerConnectPollOperation(this, name), timeout_ms, "connect", "connected", xsink),
        xsink);
    return *xsink ? -1 : 0;
}

int QoreSocket::connect(const char* name, ExceptionSink* xsink) {
   return connect(name, -1, xsink);
}

// currently hardcoded to SOCK_STREAM (tcp-only)
// opens and connects to a remote socket and negotiates an SSL connection
// for AF_INET sockets:
// * QoreSocket::connectSSL("hostname:<port_number>");
// for AF_UNIX sockets:
// * QoreSocket::connectSSL("filename");
int QoreSocket::connectSSL(ExceptionSink* xsink, const char* name, int timeout_ms, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey) {
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerConnectPollOperation(this, name, true, cert, pkey),
        timeout_ms, "connectSSL", "ssl-connected", xsink), xsink);
    return *xsink ? -1 : 0;
}

int QoreSocket::connectSSL(ExceptionSink* xsink, const char* name, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey) {
   return connectSSL(xsink, name, -1, cert, pkey);
}

int QoreSocket::connectINETSSL(ExceptionSink* xsink, const char* host, int prt, int timeout_ms,
        QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey) {
    QoreString service;
    service.sprintf("%d", prt);

    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerConnectPollOperation(this, host, service.c_str(), AF_UNSPEC, SOCK_STREAM, 0,
            true, cert, pkey),
        timeout_ms, "connectINETSSL", "ssl-connected", xsink), xsink);
    return *xsink ? -1 : 0;
}

int QoreSocket::connectINETSSL(ExceptionSink* xsink, const char* host, int prt, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey) {
   return connectINETSSL(xsink, host, prt, -1, cert, pkey);
}

int QoreSocket::connectINET2SSL(ExceptionSink* xsink, const char* name, const char* service, int family,
        int sock_type, int protocol, int timeout_ms, QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey) {
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerConnectPollOperation(this, name, service, family, sock_type, protocol,
            true, cert, pkey),
        timeout_ms, "connectINET2SSL", "ssl-connected", xsink), xsink);
    return *xsink ? -1 : 0;
}

int QoreSocket::connectUNIXSSL(ExceptionSink* xsink, const char* p, int sock_type, int protocol,
        QoreSSLCertificate* cert, QoreSSLPrivateKey* pkey) {
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerConnectPollOperation(this, p, sock_type, protocol, true, cert, pkey),
        -1, "connectUNIXSSL", "ssl-connected", xsink), xsink);
    return *xsink ? -1 : 0;
}

int QoreSocket::sendi1(char i) {
    return qore_socket_exec_send_bytes_no_exception(this, &i, 1, -1);
}

int QoreSocket::sendi2(short i) {
    // convert to network byte order
    i = htons(i);
    return qore_socket_exec_send_bytes_no_exception(this, &i, 2, -1);
}

int QoreSocket::sendi4(int i) {
    // convert to network byte order
    i = htonl(i);
    return qore_socket_exec_send_bytes_no_exception(this, &i, 4, -1);
}

int QoreSocket::sendi8(int64 i) {
    // convert to network byte order
    i = i8MSB(i);
    return qore_socket_exec_send_bytes_no_exception(this, &i, 8, -1);
}

int QoreSocket::sendi2LSB(short i) {
    // convert to LSB byte order
    i = i2LSB(i);
    return qore_socket_exec_send_bytes_no_exception(this, &i, 2, -1);
}

int QoreSocket::sendi4LSB(int i) {
    // convert to LSB byte order
    i = i4LSB(i);
    return qore_socket_exec_send_bytes_no_exception(this, &i, 4, -1);
}

int QoreSocket::sendi8LSB(int64 i) {
    // convert to LSB byte order
    i = i8LSB(i);
    return qore_socket_exec_send_bytes_no_exception(this, &i, 8, -1);
}

int QoreSocket::sendi1(char i, int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_exec_send_bytes(this, &i, 1, timeout_ms, xsink);
}

int QoreSocket::sendi2(short i, int timeout_ms, ExceptionSink* xsink) {
    // convert to network byte order
    i = htons(i);
    return qore_socket_exec_send_bytes(this, &i, 2, timeout_ms, xsink);
}

int QoreSocket::sendi4(int i, int timeout_ms, ExceptionSink* xsink) {
    // convert to network byte order
    i = htonl(i);
    return qore_socket_exec_send_bytes(this, &i, 4, timeout_ms, xsink);
}

int QoreSocket::sendi8(int64 i, int timeout_ms, ExceptionSink* xsink) {
    // convert to network byte order
    i = i8MSB(i);
    return qore_socket_exec_send_bytes(this, &i, 8, timeout_ms, xsink);
}

int QoreSocket::sendi2LSB(short i, int timeout_ms, ExceptionSink* xsink) {
    // convert to LSB byte order
    i = i2LSB(i);
    return qore_socket_exec_send_bytes(this, &i, 2, timeout_ms, xsink);
}

int QoreSocket::sendi4LSB(int i, int timeout_ms, ExceptionSink* xsink) {
    // convert to LSB byte order
    i = i4LSB(i);
    return qore_socket_exec_send_bytes(this, &i, 4, timeout_ms, xsink);
}

int QoreSocket::sendi8LSB(int64 i, int timeout_ms, ExceptionSink* xsink) {
    // convert to LSB byte order
    i = i8LSB(i);
    return qore_socket_exec_send_bytes(this, &i, 8, timeout_ms, xsink);
}

// receive integer values and convert from network byte order
int QoreSocket::recvi1(int timeout, char* val) {
    ExceptionSink xsink;
    int rc = qore_socket_exec_recv_integer(this, "recvi1", 1, val, timeout, &xsink);
    // ignore exception; we just use a return code
    if (xsink)
        xsink.clear();
    return rc;
}

int QoreSocket::recvi2(int timeout, short *val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvi2", 2, val, timeout, &xsink);
   if (rc > 0)
      *val = ntohs(*val);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int QoreSocket::recvi4(int timeout, int* val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvi4", 4, val, timeout, &xsink);
   if (rc > 0)
      *val = ntohl(*val);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int QoreSocket::recvi8(int timeout, int64 *val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvi8", 8, val, timeout, &xsink);
   if (rc > 0)
      *val = MSBi8(*val);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int QoreSocket::recvi2LSB(int timeout, short *val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvi2LSB", 2, val, timeout, &xsink);
   if (rc > 0)
      *val = LSBi2(*val);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int QoreSocket::recvi4LSB(int timeout, int* val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvi4LSB", 4, val, timeout, &xsink);
   if (rc > 0)
      *val = LSBi4(*val);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int QoreSocket::recvi8LSB(int timeout, int64 *val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvi8LSB", 8, val, timeout, &xsink);
   if (rc > 0)
      *val = LSBi8(*val);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int QoreSocket::recvu1(int timeout, unsigned char* val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvu1", 1, val, timeout, &xsink);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int QoreSocket::recvu2(int timeout, unsigned short *val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvu2", 2, val, timeout, &xsink);
   if (rc > 0)
      *val = ntohs(*val);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int QoreSocket::recvu4(int timeout, unsigned int* val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvu4", 4, val, timeout, &xsink);
   if (rc > 0)
      *val = ntohl(*val);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int QoreSocket::recvu2LSB(int timeout, unsigned short *val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvu2LSB", 2, val, timeout, &xsink);
   if (rc > 0)
      *val = LSBi2(*val);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int QoreSocket::recvu4LSB(int timeout, unsigned int* val) {
   ExceptionSink xsink;
   int rc = qore_socket_exec_recv_integer(this, "recvu4LSB", 4, val, timeout, &xsink);
   if (rc > 0)
      *val = LSBi4(*val);
   // ignore exception; we just use a return code
   if (xsink)
      xsink.clear();
   return rc;
}

int64 QoreSocket::recvi1(int timeout, char* val, ExceptionSink* xsink) {
   return qore_socket_exec_recv_integer(this, "recvi1", 1, val, timeout, xsink);
}

int64 QoreSocket::recvi2(int timeout, short *val, ExceptionSink* xsink) {
   int rc = qore_socket_exec_recv_integer(this, "recvi2", 2, val, timeout, xsink);
   if (rc > 0)
      *val = ntohs(*val);
   return rc;
}

int64 QoreSocket::recvi4(int timeout, int* val, ExceptionSink* xsink) {
   int rc = qore_socket_exec_recv_integer(this, "recvi4", 4, val, timeout, xsink);
   if (rc > 0)
      *val = ntohl(*val);
   return rc;
}

int64 QoreSocket::recvi8(int timeout, int64 *val, ExceptionSink* xsink) {
   int rc = qore_socket_exec_recv_integer(this, "recvi8", 8, val, timeout, xsink);
   if (rc > 0)
      *val = MSBi8(*val);
   return rc;
}

int64 QoreSocket::recvi2LSB(int timeout, short *val, ExceptionSink* xsink) {
   int rc = qore_socket_exec_recv_integer(this, "recvi2LSB", 2, val, timeout, xsink);
   if (rc > 0)
      *val = LSBi2(*val);
   return rc;
}

int64 QoreSocket::recvi4LSB(int timeout, int* val, ExceptionSink* xsink) {
   int rc = qore_socket_exec_recv_integer(this, "recvi4LSB", 4, val, timeout, xsink);
   if (rc > 0)
      *val = LSBi4(*val);
   return rc;
}

int64 QoreSocket::recvi8LSB(int timeout, int64 *val, ExceptionSink* xsink) {
   int rc = qore_socket_exec_recv_integer(this, "recvi8LSB", 8, val, timeout, xsink);
   if (rc > 0)
      *val = LSBi8(*val);
   return rc;
}

int64 QoreSocket::recvu1(int timeout, unsigned char* val, ExceptionSink* xsink) {
   return qore_socket_exec_recv_integer(this, "recvu1", 1, val, timeout, xsink);
}

int64 QoreSocket::recvu2(int timeout, unsigned short *val, ExceptionSink* xsink) {
   int rc = qore_socket_exec_recv_integer(this, "recvu2", 2, val, timeout, xsink);
   if (rc > 0)
      *val = ntohs(*val);
   return rc;
}

int64 QoreSocket::recvu4(int timeout, unsigned int* val, ExceptionSink* xsink) {
   int rc = qore_socket_exec_recv_integer(this, "recvu4", 4, val, timeout, xsink);
   if (rc > 0)
      *val = ntohl(*val);
   return rc;
}

int64 QoreSocket::recvu2LSB(int timeout, unsigned short *val, ExceptionSink* xsink) {
   int rc = qore_socket_exec_recv_integer(this, "recvu2LSB", 2, val, timeout, xsink);
   if (rc > 0)
      *val = LSBi2(*val);
   return rc;
}

int64 QoreSocket::recvu4LSB(int timeout, unsigned int* val, ExceptionSink* xsink) {
   int rc = qore_socket_exec_recv_integer(this, "recvu4LSB", 4, val, timeout, xsink);
   if (rc > 0)
      *val = LSBi4(*val);
   return rc;
}

int QoreSocket::send(int fd, qore_offset_t size) {
    if (!size) {
        return -1;
    }

    ExceptionSink xsink;
    SimpleRefHolder<FileInputStream> is(new FileInputStream(fd));
    int rc = qore_socket_exec_send_input_stream_poll(this, *is, size, -1, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocket::send(int fd, qore_offset_t size, int timeout_ms, ExceptionSink* xsink) {
    assert(xsink);
    if (!size) {
        return 0;
    }

    SimpleRefHolder<FileInputStream> is(new FileInputStream(fd));
    return qore_socket_exec_send_input_stream_poll(this, *is, size, timeout_ms, xsink);
}

BinaryNode* QoreSocket::recvBinary(qore_offset_t bufsize, int timeout, int* rc) {
    assert(rc);
    ExceptionSink xsink;
    BinaryNode* b = qore_socket_exec_recv_binary(this, bufsize, timeout, &xsink);
    *rc = xsink ? -1 : b ? 0 : -1;
    // ignore exception; we just use a return code
    if (xsink)
        xsink.clear();
    return b;
}

BinaryNode* QoreSocket::recvBinary(int timeout, int* rc) {
    assert(rc);
    ExceptionSink xsink;
    BinaryNode* b = qore_socket_exec_recv_binary(this, 0, timeout, &xsink);
    *rc = xsink ? -1 : b ? 0 : -1;
    // ignore exception; we just use a return code
    if (xsink) {
        xsink.clear();
    }
    return b;
}

BinaryNode* QoreSocket::recvBinary(qore_offset_t bufsize, int timeout, ExceptionSink* xsink) {
    assert(xsink);
    BinaryNodeHolder b(qore_socket_exec_recv_binary(this, bufsize, timeout, xsink));
    return *xsink ? 0 : b.release();
}

BinaryNode* QoreSocket::recvBinary(int timeout, ExceptionSink* xsink) {
    assert(xsink);
    BinaryNodeHolder b(qore_socket_exec_recv_binary(this, 0, timeout, xsink));
    return *xsink ? 0 : b.release();
}

QoreStringNode* QoreSocket::recv(qore_offset_t bufsize, int timeout, int* rc) {
    assert(rc);
    ExceptionSink xsink;
    QoreStringNode* str = qore_socket_exec_recv_string(this, bufsize, timeout, &xsink);
    *rc = xsink ? -1 : str ? 0 : -1;
    // ignore exceptions; we use only a return code
    if (xsink) {
        xsink.clear();
    }
    return str;
}

QoreStringNode* QoreSocket::recv(int timeout, int* rc) {
    assert(rc);
    ExceptionSink xsink;
    QoreStringNode* str = qore_socket_exec_recv_string(this, 0, timeout, &xsink);
    *rc = xsink ? -1 : str ? 0 : -1;
    // ignore exceptions; we use only a return code
    if (xsink) {
        xsink.clear();
    }
    return str;
}

QoreStringNode* QoreSocket::recv(qore_offset_t bufsize, int timeout, ExceptionSink* xsink) {
    assert(xsink);
    QoreStringNodeHolder str(qore_socket_exec_recv_string(this, bufsize, timeout, xsink));
    return *xsink ? 0 : str.release();
}

QoreStringNode* QoreSocket::recv(int timeout, ExceptionSink* xsink) {
    assert(xsink);
    QoreStringNodeHolder str(qore_socket_exec_recv_string(this, 0, timeout, xsink));
    return *xsink ? 0 : str.release();
}

// receive data and write to file descriptor
int QoreSocket::recv(int fd, qore_offset_t size, int timeout_ms, ExceptionSink* xsink) {
    assert(xsink);
    if (!size) {
        return 0;
    }

    SimpleRefHolder<FileOutputStream> os(new FileOutputStream(fd));
    return qore_socket_exec_recv_output_stream_poll(this, *os, size, timeout_ms, xsink);
}

// receive data and write to file descriptor
int QoreSocket::recv(int fd, qore_offset_t size, int timeout) {
    if (!size) {
        return -1;
    }

    ExceptionSink xsink;
    SimpleRefHolder<FileOutputStream> os(new FileOutputStream(fd));
    int rc = qore_socket_exec_recv_output_stream_poll(this, *os, size, timeout, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

// returns 0 for success
int QoreSocket::sendHTTPMessage(const char* method, const char* path, const char* http_version,
        const QoreHashNode* headers, const void *data, size_t size, int source) {
    ExceptionSink xsink;
    int rc = qore_socket_exec_send_http_message(this, nullptr, method, path, http_version, headers, data, size,
        nullptr, source, -1, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

// returns 0 for success
int QoreSocket::sendHTTPMessage(QoreHashNode* info, const char* method, const char* path, const char* http_version,
        const QoreHashNode* headers, const void *data, size_t size, int source) {
    ExceptionSink xsink;
    int rc = qore_socket_exec_send_http_message(this, info, method, path, http_version, headers, data, size,
        nullptr, source, -1, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocket::sendHTTPMessage(ExceptionSink* xsink, QoreHashNode* info, const char* method, const char* path,
        const char* http_version, const QoreHashNode* headers, const void *data, size_t size, int source) {
    return qore_socket_exec_send_http_message(this, info, method, path, http_version, headers, data, size,
        nullptr, source, -1, xsink);
}

int QoreSocket::sendHTTPMessage(ExceptionSink* xsink, QoreHashNode* info, const char* method, const char* path,
        const char* http_version, const QoreHashNode* headers, const void *data, size_t size, int source,
        int timeout_ms) {
    return qore_socket_exec_send_http_message(this, info, method, path, http_version, headers, data, size,
        nullptr, source, timeout_ms, xsink);
}

int QoreSocket::sendHTTPMessageWithCallback(ExceptionSink* xsink, QoreHashNode *info, const char* method,
        const char *path, const char *http_version, const QoreHashNode *headers,
        const ResolvedCallReferenceNode& send_callback, int source, int timeout_ms) {
    return qore_socket_exec_send_http_message_callback(this, info, method, path, http_version, headers,
        &send_callback, source, timeout_ms, nullptr, xsink);
}

// returns 0 for success
int QoreSocket::sendHTTPResponse(int code, const char* desc, const char* http_version, const QoreHashNode* headers,
    const void *data, size_t size, int source) {
    ExceptionSink xsink;
    int rc = qore_socket_exec_send_http_response(this, nullptr, code, desc, http_version, headers, data, size,
        nullptr, source, -1, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocket::sendHTTPResponse(ExceptionSink* xsink, int code, const char* desc, const char* http_version,
    const QoreHashNode* headers, const void *data, size_t size, int source) {
    return qore_socket_exec_send_http_response(this, nullptr, code, desc, http_version, headers, data, size,
        nullptr, source, -1, xsink);
}

int QoreSocket::sendHTTPResponse(ExceptionSink* xsink, int code, const char* desc, const char* http_version,
    const QoreHashNode* headers, const void *data, size_t size, int source, int timeout_ms) {
    return qore_socket_exec_send_http_response(this, nullptr, code, desc, http_version, headers, data, size,
        nullptr, source, timeout_ms, xsink);
}

int QoreSocket::sendHTTPResponse(ExceptionSink* xsink, QoreHashNode* info, int code, const char* desc,
    const char* http_version, const QoreHashNode* headers, const void *data, size_t size, int source,
    int timeout_ms) {
    return qore_socket_exec_send_http_response(this, info, code, desc, http_version, headers, data, size,
        nullptr, source, timeout_ms, xsink);
}

AbstractQoreNode* QoreSocket::readHTTPHeader(int timeout, int* rc, int source) {
    assert(rc);
    ExceptionSink xsink;
    qore_offset_t nrc;
    AbstractQoreNode* n = qore_socket_exec_read_http_header(this, nullptr, timeout, &nrc, source, &xsink);
    *rc = (int)nrc;
    // ignore exception; we just use a return code
    if (xsink)
        xsink.clear();
    return n;
}

// rc is:
//    0 for remote end shutdown
//   -1 for socket error
//   -2 for socket not open
//   -3 for timeout
AbstractQoreNode* QoreSocket::readHTTPHeader(QoreHashNode* info, int timeout, int* rc, int source) {
    assert(rc);
    ExceptionSink xsink;
    qore_offset_t nrc;
    AbstractQoreNode* n = qore_socket_exec_read_http_header(this, info, timeout, &nrc, source, &xsink);
    *rc = (int)nrc;
    // ignore exception; we just use a return code
    if (xsink)
        xsink.clear();
    return n;
}

QoreHashNode* QoreSocket::readHTTPHeader(ExceptionSink* xsink, QoreHashNode* info, int timeout, int source) {
    assert(xsink);
    return qore_socket_exec_read_http_header(this, info, timeout, nullptr, source, xsink);
}

QoreStringNode* QoreSocket::readHTTPHeaderString(ExceptionSink* xsink, int timeout, int source) {
    assert(xsink);
    return qore_socket_exec_read_http_header_string(this, timeout, source, xsink);
}

// receive a binary message in HTTP chunked format
QoreHashNode* QoreSocket::readHTTPChunkedBodyBinary(int timeout, ExceptionSink* xsink, int source) {
    return qore_socket_exec_read_http_chunked_body(this, timeout, true, false, "readHTTPChunkedBodyBinary",
        source, xsink);
}

// receive a message in HTTP chunked format
QoreHashNode* QoreSocket::readHTTPChunkedBody(int timeout, ExceptionSink* xsink, int source) {
    return qore_socket_exec_read_http_chunked_body(this, timeout, false, false, "readHTTPChunkedBody",
        source, xsink);
}

QoreHashNode* QoreSocket::readHttpChunk(int timeout, ExceptionSink* xsink) {
    return qore_socket_exec_read_http_chunked_body(this, timeout, true, true, "readHTTPChunk",
        QORE_SOURCE_SOCKET, xsink);
}

QoreHashNode* QoreSocket::parseServerSentEvent(ExceptionSink* xsink, const QoreString& buf) {
    return parseSseEvent(xsink, buf);
}

QoreHashNode* QoreSocket::readServerSentEvent(ExceptionSink* xsink, const QoreStringNode* content_encoding,
        int timeout_ms) {
    return readServerSentEvent(xsink, content_encoding, timeout_ms, 0);
}

QoreHashNode* QoreSocket::readServerSentEvent(ExceptionSink* xsink, const QoreStringNode* content_encoding,
        int timeout_ms, int64 max_event_size) {
    return qore_socket_exec_read_server_sent_event(this,
        CompressionTransforms::getContentCodingAlgorithm(content_encoding ? content_encoding->c_str() : nullptr),
        max_event_size, timeout_ms, xsink);
}

bool QoreSocket::isDataAvailable(int timeout) const {
    ExceptionSink xsink;
    int rc = qore_socket_exec_is_data_available(const_cast<QoreSocket*>(this), timeout, &xsink);
    // ignore exception; we just use a return code
    if (xsink)
        xsink.clear();
    return rc;
}

bool QoreSocket::isWriteFinished(int timeout) const {
    ExceptionSink xsink;
    int rc = qore_socket_exec_wait_readiness(const_cast<QoreSocket*>(this), timeout, SOCK_POLLOUT,
        "isWriteFinished", "waiting-write", "write-ready", &xsink);
    // ignore exception; we just use a return code
    if (xsink)
        xsink.clear();
    return rc;
}

bool QoreSocket::isDataAvailable(ExceptionSink* xsink, int timeout) const {
    return qore_socket_exec_is_data_available(const_cast<QoreSocket*>(this), timeout, xsink);
}

bool QoreSocket::isWriteFinished(ExceptionSink* xsink, int timeout) const {
    return qore_socket_exec_wait_readiness(const_cast<QoreSocket*>(this), timeout, SOCK_POLLOUT,
        "isWriteFinished", "waiting-write", "write-ready", xsink) > 0;
}

int QoreSocket::asyncIoWait(int timeout_ms, bool read, bool write) const {
    assert(read || write);
    if (!read && !write) {
        return 0;
    }

    ExceptionSink xsink;
    int events = (read ? SOCK_POLLIN : 0) | (write ? SOCK_POLLOUT : 0);
    const char* waiting_state = read && write ? "waiting-io" : read ? "waiting-read" : "waiting-write";
    const char* ready_state = read && write ? "io-ready" : read ? "read-ready" : "write-ready";
    int rc = qore_socket_exec_wait_readiness(const_cast<QoreSocket*>(this), timeout_ms, events, "asyncIoWait",
        waiting_state, ready_state, &xsink);
    // ignore exception; we just use a return code
    if (xsink)
        xsink.clear();
    return rc;
}

int QoreSocket::upgradeClientToSSL(ExceptionSink* xsink, int timeout_ms, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey) {
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerSslUpgradePollOperation(this, false, cert, pkey),
        timeout_ms, "upgradeClientToSSL", "ssl-upgraded", xsink), xsink);
    return *xsink ? -1 : 0;
}

int QoreSocket::upgradeServerToSSL(ExceptionSink* xsink, int timeout_ms, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey) {
    QoreSocketRawAsyncIoGuard io_guard(*priv, xsink, NB_ALL);
    if (!io_guard) {
        return -1;
    }

    ValueHolder rv(qore_socket_exec_poll(this,
        new QoreSocketControllerSslUpgradePollOperation(this, true, cert, pkey),
        timeout_ms, "upgradeServerToSSL", "ssl-upgraded", xsink), xsink);
    return *xsink ? -1 : 0;
}

static bool qore_socket_parse_bind_name(const char* bind_name, std::string& host, std::string& service,
        int& family) {
    const char* p = strrchr(bind_name, ':');
    if (!p) {
        return false;
    }

    host.assign(bind_name, p - bind_name);
    service = p + 1;

    // If the address is bracketed like [<addr>]:<port>, bind as IPv6.
    if (host.size() > 2 && host.front() == '[' && host.back() == ']') {
        host.erase(host.size() - 1);
        host.erase(0, 1);
        family = AF_INET6;
    } else {
        // Otherwise preserve the legacy parser: a colon in the host portion means IPv6, else IPv4.
        family = host.find(':') == std::string::npos ? AF_INET : AF_INET6;
    }
    return true;
}

//! Returns the sandbox protocol flag for a socket of the given address family and type
static int qore_socket_sandbox_proto(int family, int socktype) {
#ifndef _Q_WINDOWS
    if (family == AF_UNIX) {
        return QSEC_NET_UNIX;
    }
#endif
    return socktype == SOCK_STREAM ? QSEC_NET_TCP : socktype == SOCK_DGRAM ? QSEC_NET_UDP : QSEC_NET_ALL;
}

//! Sets the error number of a socket operation that the sandbox denied
/** A denial is reported with an exception; the error number is also set, so that an API that reports errors with a
    return code and the error number, such as Socket::bind(), does not report a failure without an error.
*/
static void qore_socket_set_sandbox_denied_error() {
#ifdef _Q_WINDOWS
    sock_set_raw_error(WSAEACCES);
#else
    sock_set_raw_error(EACCES);
#endif
}

//! Sets the error number of a bind whose name resolved to no address that can be bound
static void qore_socket_set_bind_no_address_error() {
#ifdef _Q_WINDOWS
    sock_set_raw_error(WSAEADDRNOTAVAIL);
#else
    sock_set_raw_error(EADDRNOTAVAIL);
#endif
}

#ifndef _Q_WINDOWS
int qore_socket_check_unix_path(const char* path, const char* err, ExceptionSink* xsink) {
    // the path must fit the socket address with its terminator: a longer one would be shortened when it is copied,
    // so that the socket file reached would not be the one named, which every check judges (issue #6910)
    size_t len = strlen(path);
    if (len >= sizeof(((struct sockaddr_un*)nullptr)->sun_path)) {
        sock_set_raw_error(ENAMETOOLONG);
        xsink->raiseException(err, "UNIX socket path is %d bytes long; the maximum is %d bytes: '%s'", (int)len,
            (int)sizeof(((struct sockaddr_un*)nullptr)->sun_path) - 1, path);
        return -1;
    }
    return 0;
}

//! Applies the rules of a sandbox for a UNIX socket path; see qore_socket_check_unix_sandbox()
/** Also used for the UNIX socket destinations of a DBI connection (qore#5747)

    @return 0 if allowed, -1 if denied (an exception is raised)
*/
DLLLOCAL int qore_socket_check_unix_sandbox_rules(QoreSandboxManager& sm, const char* path, bool bind,
        ExceptionSink* xsink, const char* canon) {
    if (qore_socket_check_unix_path(path, bind ? "SOCKET-BIND-ERROR" : "SOCKET-CONNECT-ERROR", xsink)) {
        return -1;
    }
    struct sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
    const struct sockaddr* sa = reinterpret_cast<const struct sockaddr*>(&addr);
    if (bind ? !sm.checkNetworkBind(sa, sizeof(addr), QSEC_NET_UNIX, xsink)
            : !sm.checkNetworkAccess(path, sa, sizeof(addr), QSEC_NET_UNIX, xsink)) {
        return -1;
    }
    int mode = bind ? (QSEC_CREATE | QSEC_WRITE) : (QSEC_READ | QSEC_WRITE);
    if (canon ? !QoreSandboxComposition::checkCanonicalFilesystemAccess(sm, canon, path, mode, xsink)
            : !sm.checkFilesystemAccess(path, mode, xsink)) {
        return -1;
    }
    return 0;
}

#ifdef __APPLE__
#ifdef DEBUG
//! debug builds: true if the per-thread working directory is not used, so that the fallback is tested (qore#7518)
DLLLOCAL std::atomic<bool> qore_dbg_unix_pin_no_thread_cwd{false};
#endif

int (*qore_pthread_fchdir_np())(int) {
    // a private function of libSystem (macOS 10.12+), resolved once at run time: not linked, so that a system without
    // it uses the fallback
    static int (*fchdir_np)(int) = reinterpret_cast<int (*)(int)>(dlsym(RTLD_DEFAULT, "pthread_fchdir_np"));
#ifdef DEBUG
    if (qore_dbg_unix_pin_no_thread_cwd.load(std::memory_order_relaxed)) {
        return nullptr;
    }
#endif
    return fchdir_np;
}
#endif

int qore_socket_pin_unix_path(QoreSandboxManager& sm, const char* path, bool bind, struct sockaddr_un& addr,
        QoreUnixSocketPin& upin, ExceptionSink* xsink) {
    assert(upin.fd < 0);
    const char* err = bind ? "SOCKET-BIND-ERROR" : "SOCKET-CONNECT-ERROR";
    // a bind creates the entry of the socket file, and does not follow a link as its last component; a connection
    // reaches the socket file that the name reaches
    QoreSandboxPinnedPath pin;
    int rc = q_sandbox_pin_path(sm, path, bind ? (QSEC_CREATE | QSEC_WRITE) : (QSEC_READ | QSEC_WRITE), bind, pin,
        xsink);
    if (rc == -1) {
        // a denial (the only exception that pinning raises)
        qore_socket_set_sandbox_denied_error();
        return -1;
    }
    if (rc) {
        // the error of the operation, as without a policy
        sock_set_raw_error(errno);
        xsink->raiseErrnoException(err, errno, "error %s UNIX socket '%s'", bind ? "binding" : "connecting to", path);
        return -1;
    }
    if (pin.alias) {
        qore_socket_set_sandbox_denied_error();
        xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: a descriptor alias is not a UNIX "
            "socket path", path);
        return -1;
    }
    addr = {};
    addr.sun_family = AF_UNIX;
    upin.canon = pin.canon;
#if defined(__linux__)
    // the socket file is reached through the procfs link of the descriptor held, which reaches the object held;
    // /proc/thread-self is preferred, as /proc/self cannot be reached once the leader of the thread group has ended
    const char* procfd = !faccessat(AT_FDCWD, "/proc/thread-self/fd", X_OK, 0) ? "/proc/thread-self/fd"
        : "/proc/self/fd";
    if (faccessat(AT_FDCWD, procfd, X_OK, 0)) {
        qore_socket_set_sandbox_denied_error();
        xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: the path cannot be pinned without "
            "procfs", path);
        return -1;
    }
    int n;
    if (bind) {
        upin.leaf = pin.leaf;
        upin.fd = pin.dirfd;
        pin.dirfd = -1;
        n = snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/%d/%s", procfd, upin.fd, upin.leaf.c_str());
        // a name that does not fit with /proc/thread-self may fit with /proc/self
        if ((n < 0 || (size_t)n >= sizeof(addr.sun_path)) && strcmp(procfd, "/proc/self/fd")
                && !faccessat(AT_FDCWD, "/proc/self/fd", X_OK, 0)) {
            n = snprintf(addr.sun_path, sizeof(addr.sun_path), "/proc/self/fd/%d/%s", upin.fd, upin.leaf.c_str());
        }
    } else {
        // the socket file is opened without following a link (O_PATH opens no file)
        int fd;
        do {
            fd = qore_move_internal_descriptor(openat(pin.dirfd, pin.leaf.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC));
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            int e = errno;
            if (e == ELOOP) {
                qore_socket_set_sandbox_denied_error();
                xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: the path changed while it "
                    "was checked", path);
                return -1;
            }
            sock_set_raw_error(e);
            xsink->raiseErrnoException(err, e, "error connecting to UNIX socket '%s'", path);
            return -1;
        }
        upin.fd = fd;
        struct stat sbuf;
        if (!fstat(fd, &sbuf) && S_ISLNK(sbuf.st_mode)) {
            qore_socket_set_sandbox_denied_error();
            xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: the path changed while it was "
                "checked", path);
            return -1;
        }
        n = snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/%d", procfd, upin.fd);
    }
    if (n < 0 || (size_t)n >= sizeof(addr.sun_path)) {
        sock_set_raw_error(ENAMETOOLONG);
        xsink->raiseException(err, "the UNIX socket path '%s' cannot be reached through its pinned directory: the "
            "name of the socket file is too long", path);
        return -1;
    }
    return 0;
#elif defined(__APPLE__) || defined(__FreeBSD__)
#ifdef __FreeBSD__
    // the address is relative to the directory held (bindat(), connectat())
    if (pin.leaf.size() >= sizeof(addr.sun_path)) {
#else
    // macOS binds and connects relative to the directory held through the working directory of the thread
    // (pthread_fchdir_np(), when available); otherwise, the canonical path checked is used, whose components were
    // opened without following a link; the directory held removes the socket file on close
    int (*fchdir_np)(int) = qore_pthread_fchdir_np();
    bool thread_cwd = fchdir_np;
    if ((thread_cwd ? pin.leaf.size() : pin.canon.size()) >= sizeof(addr.sun_path)) {
#endif
        sock_set_raw_error(ENAMETOOLONG);
#ifdef __FreeBSD__
        xsink->raiseException(err, "UNIX socket name '%s' is too long", pin.leaf.c_str());
#else
        if (thread_cwd) {
            xsink->raiseException(err, "UNIX socket name '%s' is too long", pin.leaf.c_str());
        } else {
            xsink->raiseException(err, "the canonical path of UNIX socket '%s' is too long: '%s'", path,
                pin.canon.c_str());
        }
#endif
        return -1;
    }
    if (!bind) {
        // connectat() follows a link: the socket file is checked not to be one
        struct stat sbuf;
        if (!fstatat(pin.dirfd, pin.leaf.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW) && S_ISLNK(sbuf.st_mode)) {
            qore_socket_set_sandbox_denied_error();
            xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: the path changed while it was "
                "checked", path);
            return -1;
        }
    }
    upin.leaf = pin.leaf;
    upin.fd = pin.dirfd;
    pin.dirfd = -1;
#ifdef __FreeBSD__
    upin.at = true;
    strncpy(addr.sun_path, upin.leaf.c_str(), sizeof(addr.sun_path) - 1);
#else
    upin.thread_cwd = thread_cwd;
    upin.fchdir_np = fchdir_np;
    strncpy(addr.sun_path, thread_cwd ? upin.leaf.c_str() : pin.canon.c_str(), sizeof(addr.sun_path) - 1);
#endif
    return 0;
#else
    // a system that can reach a socket file neither through procfs nor relative to a directory: the path is denied
    // rather than raced
    qore_socket_set_sandbox_denied_error();
    xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: UNIX socket paths cannot be pinned on "
        "this system", path);
    return -1;
#endif
}
#endif

//! Checks that the sandbox allows the UNIX socket path to be created (bind) or connected to
/** A UNIX socket is a file: the network policy decides whether UNIX sockets may be used at all, and the filesystem
    policy decides which socket files may be reached, so a sandbox without filesystem access cannot reach a local
    service such as a container or database daemon through its socket file.
*/
static int qore_socket_check_unix_sandbox(QoreSandboxManager* sm, const char* path, bool bind,
        ExceptionSink* xsink) {
#ifdef _Q_WINDOWS
    return 0;
#else
    if (!sm) {
        return 0;
    }
    if (qore_socket_check_unix_sandbox_rules(*sm, path, bind, xsink, nullptr)) {
        qore_socket_set_sandbox_denied_error();
        return -1;
    }
    return 0;
#endif
}

void QoreConnectionDestinations::add(const char* host, const struct sockaddr* addr, socklen_t addrlen, int proto,
        const std::string& canon) {
    assert(addr);
    assert(addrlen > 0 && static_cast<size_t>(addrlen) <= sizeof(struct sockaddr_storage));
    Destination d;
    d.host = host ? host : "";
    d.proto = proto;
    d.canon = canon;
    // an address that cannot be stored is recorded as unresolved, which no sandbox can decide on
    if (addr && addrlen > 0 && static_cast<size_t>(addrlen) <= sizeof(struct sockaddr_storage)) {
        memcpy(&d.addr, addr, addrlen);
        d.addrlen = addrlen;
    }
    destinations.push_back(std::move(d));
}

void QoreConnectionDestinations::addUnresolved(const char* host, int proto) {
    Destination d;
    d.host = host ? host : "";
    d.proto = proto;
    destinations.push_back(std::move(d));
}

int QoreConnectionDestinations::check(QoreSandboxManager& sm, ExceptionSink* xsink) const {
    // a connection always leads somewhere; a record without a destination cannot be decided on
    assert(!destinations.empty());
    if (destinations.empty()) {
        return 1;
    }
    // a denied destination is reported even when another one is unresolved
    int rv = 0;
    for (const Destination& d : destinations) {
        if (!d.addrlen) {
            rv = 1;
            continue;
        }
#ifndef _Q_WINDOWS
        if (d.proto == QSEC_NET_UNIX) {
            // the socket file connected to is checked by the canonical path pinned, if any (qore#7518)
            if (qore_socket_check_unix_sandbox_rules(sm, d.host.c_str(), false, xsink,
                    d.canon.empty() ? nullptr : d.canon.c_str())) {
                return -1;
            }
            continue;
        }
#endif
        if (!sm.checkNetworkAccess(d.host.empty() ? nullptr : d.host.c_str(),
                reinterpret_cast<const struct sockaddr*>(&d.addr), d.addrlen, d.proto, xsink)) {
            return -1;
        }
    }
    return rv;
}

static int qore_socket_bind_unix_direct(QoreSocket* s, const char* name, int socktype, int protocol,
        QoreSandboxManager* sandbox_manager, ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    qore_socket_close_private_from_controller(priv);
    if (qore_socket_check_unix_sandbox(sandbox_manager, name, true, xsink)) {
        return -1;
    }
#ifndef _Q_WINDOWS
    // the socket file is created in the directory checked (qore#7518)
    if (sandbox_manager) {
        QoreUnixSocketPin upin;
        struct sockaddr_un addr;
        if (qore_socket_pin_unix_path(*sandbox_manager, name, true, addr, upin, xsink)) {
            return -1;
        }
        return priv->bindUNIX(xsink, name, socktype, protocol, &addr, &upin);
    }
#endif
    return priv->bindUNIX(xsink, name, socktype, protocol);
}

//! Puts the IPv6 wildcard address for the resolved port at the front of the stream socket bind candidates
/** A bind with neither an address nor an address family is a request to bind on all interfaces, but the passive
    lookup for it resolves only the IPv4 wildcard address.  A socket bound there cannot be reached over IPv6, not
    even over the loopback address \c ::1 that \c "localhost" resolves to first (RFC 6724), and an unrelated IPv6
    socket can hold the same port number, so a client may connect to a different service entirely.  A dual-stack
    socket on the IPv6 wildcard address serves both address families.  Linux refuses its bind if another socket uses
    the port for IPv4, and assigns a port that is free in both families; macOS does neither, so on macOS the bind
    checks the port for IPv4 itself; see qore_socket_bind_unshadowed().

    Datagram sockets keep the resolved IPv4 wildcard address, because the application addresses each datagram with
    the address family of the socket.

    @return true if the IPv6 wildcard address is the first candidate, false if no IPv4 wildcard address for a
    stream socket was resolved
*/
static bool qore_socket_add_dual_stack_wildcard(std::vector<SocketResolvedAddrInfo>& addrs) {
    for (size_t i = 0, e = addrs.size(); i < e; ++i) {
        const SocketResolvedAddrInfo& ai = addrs[i];
        if (ai.family != AF_INET || ai.socktype != SOCK_STREAM
                || reinterpret_cast<const struct sockaddr_in*>(&ai.addr)->sin_addr.s_addr != htonl(INADDR_ANY)) {
            continue;
        }
        SocketResolvedAddrInfo ai6;
        ai6.family = AF_INET6;
        ai6.socktype = ai.socktype;
        ai6.protocol = ai.protocol;
        ai6.addrlen = sizeof(struct sockaddr_in6);
        struct sockaddr_in6* in6 = reinterpret_cast<struct sockaddr_in6*>(&ai6.addr);
        in6->sin6_family = AF_INET6;
        in6->sin6_port = reinterpret_cast<const struct sockaddr_in*>(&ai.addr)->sin_port;
        in6->sin6_addr = in6addr_any;
        addrs.insert(addrs.begin(), std::move(ai6));
        return true;
    }
    return false;
}

//! Returns true if the error means that the system cannot use IPv6 sockets or addresses
static bool qore_socket_ipv6_unavailable(int err) {
#ifdef _Q_WINDOWS
    return err == WSAEAFNOSUPPORT || err == WSAEPROTONOSUPPORT || err == WSAEADDRNOTAVAIL;
#else
    return err == EAFNOSUPPORT || err == EPROTONOSUPPORT || err == EADDRNOTAVAIL;
#endif
}

//! The maximum number of ephemeral ports tried for a TCP socket bound to a name whose port is in use in another family
static constexpr unsigned QORE_BIND_RESERVATION_MAX_PORTS = 64;

#ifdef DARWIN
//! Returns true if the sandbox, if any, allows a bind of the address
static bool qore_socket_bind_check_allowed(QoreSandboxManager* sandbox_manager, const struct sockaddr_in& sin,
        int socktype) {
    if (!sandbox_manager) {
        return true;
    }
    ExceptionSink check_xsink;
    bool allowed = sandbox_manager->checkNetworkBind(reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin),
        qore_socket_sandbox_proto(AF_INET, socktype), &check_xsink);
    check_xsink.clear();
    return allowed;
}

//! Returns an IPv4 socket address
static struct sockaddr_in qore_socket_ipv4_addr(uint32_t address, int port) {
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_len = sizeof(sin);
    sin.sin_family = AF_INET;
    sin.sin_port = htons(static_cast<uint16_t>(port));
    sin.sin_addr.s_addr = htonl(address);
    return sin;
}

//! Returns true if a socket of the type uses the port on the IPv4 address
/** The socket that probes the address reuses it, so a connection on the port, also one in \c TIME_WAIT, does not
    refuse it, but a listening socket, or a bound datagram socket, on the address does.  An address that the sandbox
    does not allow is not probed.

    The probe also reuses the port if the socket that is bound does (\a reuseport), so that it is not refused by a
    socket that the bind shares the port with.  Since macOS 26, a bind of the IPv4 wildcard address that does not
    reuse the port is refused when a dual-stack IPv6 socket on the IPv6 wildcard address holds the port, also if
    that socket does not listen, whereas a dual-stack socket that reuses the port can share it with another one;
    without the option, a dual-stack bind that reuses the port of such a socket was refused by its own probe.
*/
static bool qore_socket_ipv4_port_used(int socktype, uint32_t address, int port, bool reuseport,
        QoreSandboxManager* sandbox_manager) {
    struct sockaddr_in sin = qore_socket_ipv4_addr(address, port);
    if (!qore_socket_bind_check_allowed(sandbox_manager, sin, socktype)) {
        return false;
    }
    int fd = qore_socket_cloexec_internal(AF_INET, socktype, 0);
    if (fd == QORE_INVALID_SOCKET) {
        return false;
    }
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (SETSOCKOPT_ARG_4)&opt, sizeof(int));
#ifdef SO_REUSEPORT
    if (reuseport) {
        setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, (SETSOCKOPT_ARG_4)&opt, sizeof(int));
    }
#endif
    bool used = ::bind(fd, reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin)) == QORE_SOCKET_ERROR
        && sock_get_raw_error() == EADDRINUSE;
    qore_socket_private::closeDescriptor(fd);
    return used;
}

//! Returns true if a bind of the socket to the address serves IPv4 clients on all interfaces
/** That is a bind of an IPv4 socket to 0.0.0.0, or of a dual-stack IPv6 socket to the IPv6 wildcard address.
*/
static bool qore_socket_bind_serves_ipv4_wildcard(int sock, const struct sockaddr* addr) {
    if (addr->sa_family == AF_INET) {
        return reinterpret_cast<const struct sockaddr_in*>(addr)->sin_addr.s_addr == htonl(INADDR_ANY);
    }
    if (addr->sa_family != AF_INET6
        || !IN6_IS_ADDR_UNSPECIFIED(&reinterpret_cast<const struct sockaddr_in6*>(addr)->sin6_addr)) {
        return false;
    }
    int v6only = 1;
    socklen_t len = sizeof(v6only);
    return !getsockopt(sock, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, &len) && !v6only;
}

//! Binds a dual-stack IPv6 socket on the IPv6 wildcard address to a port that no IPv4 socket uses
/** The system assigns the port to an IPv4 socket on 0.0.0.0, which keeps the port while the IPv6 socket binds it,
    and the system assigns no port that an IPv4 socket uses on any address.  A port in use in IPv6 is replaced by
    another, whose IPv4 socket also keeps the rejected port until the bind is done, so that the system does not
    assign it again; after \c QORE_BIND_RESERVATION_MAX_PORTS ports, or if no IPv4 socket can be bound, the system
    assigns the port of the IPv6 socket.
*/
static int qore_socket_bind_ipv4_free_port(int sock, const struct sockaddr* addr, size_t addrlen, int socktype,
        QoreSandboxManager* sandbox_manager) {
    struct sockaddr_in any = qore_socket_ipv4_addr(INADDR_ANY, 0);
    if (!qore_socket_bind_check_allowed(sandbox_manager, any, socktype)) {
        return ::bind(sock, addr, addrlen);
    }
    assert(addrlen <= sizeof(struct sockaddr_storage));
    struct sockaddr_storage bind_addr;
    memcpy(&bind_addr, addr, addrlen);

    // the IPv4 sockets holding the ports tried; closing them keeps the error number of the bind
    struct Holders {
        std::vector<int> fds;
        ~Holders() {
            int err = sock_get_raw_error();
            for (int fd : fds) {
                qore_socket_private::closeDescriptor(fd);
            }
            sock_set_raw_error(err);
        }
    } holders;
    for (unsigned n = 0; n < QORE_BIND_RESERVATION_MAX_PORTS; ++n) {
        int fd = qore_socket_cloexec_internal(AF_INET, socktype, 0);
        if (fd == QORE_INVALID_SOCKET) {
            break;
        }
        holders.fds.push_back(fd);
        struct sockaddr_in held = any;
        socklen_t len = sizeof(held);
        if (::bind(fd, reinterpret_cast<const struct sockaddr*>(&any), sizeof(any)) == QORE_SOCKET_ERROR
            || getsockname(fd, reinterpret_cast<struct sockaddr*>(&held), &len)) {
            break;
        }
        reinterpret_cast<struct sockaddr_in6*>(&bind_addr)->sin6_port = held.sin_port;
        if (::bind(sock, reinterpret_cast<const struct sockaddr*>(&bind_addr), addrlen) != QORE_SOCKET_ERROR) {
            return 0;
        }
        if (sock_get_raw_error() != EADDRINUSE) {
            return QORE_SOCKET_ERROR;
        }
    }
    return ::bind(sock, addr, addrlen);
}

//! The addresses that a TCP or UDP socket serves on its port, for the port checks of macOS
/** Each address family has no address, one address, or all of its addresses: a socket on the wildcard address of
    its family serves all of them, and a dual-stack IPv6 socket on the IPv6 wildcard address also serves all IPv4
    addresses.
*/
struct QoreSocketServedAddrs {
    enum Kind : unsigned char { NONE, ONE, ALL };
    Kind v4 = NONE;
    Kind v6 = NONE;
    struct in_addr a4 = {};
    struct in6_addr a6 = {};

    //! sets the addresses of an IPv4 socket bound to the address
    DLLLOCAL void setIpv4(const struct in_addr& addr) {
        v4 = addr.s_addr == htonl(INADDR_ANY) ? ALL : ONE;
        a4 = addr;
    }

    //! sets the addresses of an IPv6 socket bound to the address
    DLLLOCAL void setIpv6(const struct in6_addr& addr, bool v6only) {
        if (IN6_IS_ADDR_UNSPECIFIED(&addr)) {
            v6 = ALL;
            v4 = v6only ? NONE : ALL;
        } else if (IN6_IS_ADDR_V4MAPPED(&addr)) {
            struct in_addr mapped;
            memcpy(&mapped, &addr.s6_addr[12], sizeof(mapped));
            setIpv4(mapped);
        } else {
            v6 = ONE;
            a6 = addr;
        }
    }

    //! sets the addresses of a socket bound to the address; returns false if it is not an IPv4 or IPv6 address
    DLLLOCAL bool set(const struct sockaddr* addr, bool v6only) {
        if (addr->sa_family == AF_INET) {
            setIpv4(reinterpret_cast<const struct sockaddr_in*>(addr)->sin_addr);
            return true;
        }
        if (addr->sa_family == AF_INET6) {
            setIpv6(reinterpret_cast<const struct sockaddr_in6*>(addr)->sin6_addr, v6only);
            return true;
        }
        return false;
    }

    //! returns true if the socket serves all addresses of a family
    DLLLOCAL bool isWildcard() const {
        return v4 == ALL || v6 == ALL;
    }

    //! returns true if the sockets serve an address in common
    DLLLOCAL bool overlaps(const QoreSocketServedAddrs& other) const {
        return overlaps(v4, other.v4, !memcmp(&a4, &other.a4, sizeof(a4)))
            || overlaps(v6, other.v6, !memcmp(&a6, &other.a6, sizeof(a6)));
    }

    //! returns true if the sockets serve the same addresses
    DLLLOCAL bool sameAs(const QoreSocketServedAddrs& other) const {
        return v4 == other.v4 && v6 == other.v6 && (v4 != ONE || !memcmp(&a4, &other.a4, sizeof(a4)))
            && (v6 != ONE || !memcmp(&a6, &other.a6, sizeof(a6)));
    }

private:
    DLLLOCAL static bool overlaps(Kind k1, Kind k2, bool same_address) {
        if (k1 == NONE || k2 == NONE) {
            return false;
        }
        return k1 == ALL || k2 == ALL || same_address;
    }
};

//! A socket of the system's socket table that is bound to a port and not connected
struct QoreSocketTableEntry {
    QoreSocketServedAddrs addrs;
    int port = 0;
    bool listening = false;
    //! the socket's options, such as SO_REUSEADDR and SO_REUSEPORT
    int options = 0;
    uid_t uid = 0;
    //! the process whose descriptor the socket is, if found in the process descriptors; 0 otherwise
    pid_t pid = 0;
};

#ifdef DEBUG
//! the number of scans of the process descriptors made by the thread (see qore_socket_descriptor_scan_count())
static thread_local size_t qore_socket_descriptor_scans = 0;
//! the test scope of the port checks made by the thread (see qore_socket_port_check_test_scope())
static thread_local int qore_socket_test_scope = 0;

//! Adds the identities of the sockets of this process to @a ids, as the socket table gives them (\c xso_so)
static void qore_socket_own_socket_ids(std::unordered_set<uint64_t>& ids) {
    pid_t self = getpid();
    int needed = proc_pidinfo(self, PROC_PIDLISTFDS, 0, nullptr, 0);
    if (needed <= 0 || needed > INT_MAX - 4096) {
        return;
    }
    std::vector<proc_fdinfo> fds((needed + 4096) / sizeof(proc_fdinfo));
    int got = proc_pidinfo(self, PROC_PIDLISTFDS, 0, fds.data(), static_cast<int>(fds.size() * sizeof(proc_fdinfo)));
    if (got <= 0) {
        return;
    }
    size_t fd_count = std::min(fds.size(), static_cast<size_t>(got) / sizeof(proc_fdinfo));
    for (size_t j = 0; j < fd_count; ++j) {
        if (fds[j].proc_fdtype != PROX_FDTYPE_SOCKET) {
            continue;
        }
        socket_fdinfo info;
        if (proc_pidfdinfo(self, fds[j].proc_fd, PROC_PIDFDSOCKETINFO, &info, sizeof(info)) == sizeof(info)) {
            ids.insert(info.psi.soi_so);
        }
    }
}
#endif

//! the maximum number of parent processes that qore_socket_is_descendant() follows
static constexpr unsigned QORE_SOCKET_MAX_PROCESS_DEPTH = 256;

//! Returns true if the process is this process or one of its descendants, or if that cannot be told
/** @param pid the process
    @param self this process
    @param known the processes already checked, with the result; the processes checked are added
*/
static bool qore_socket_is_descendant(pid_t pid, pid_t self, std::unordered_map<pid_t, bool>& known) {
    std::vector<pid_t> chain;
    bool rv = true;
    for (unsigned depth = 0; ; ++depth) {
        if (pid == self) {
            rv = true;
            break;
        }
        auto i = known.find(pid);
        if (i != known.end()) {
            rv = i->second;
            break;
        }
        if (pid <= 1) {
            rv = false;
            break;
        }
        if (depth == QORE_SOCKET_MAX_PROCESS_DEPTH) {
            // cannot be told
            rv = true;
            break;
        }
        chain.push_back(pid);
        struct proc_bsdinfo info;
        if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != static_cast<int>(sizeof(info))) {
            // the process has ended or cannot be read: it cannot be told
            rv = true;
            break;
        }
        pid = static_cast<pid_t>(info.pbi_ppid);
    }
    for (pid_t p : chain) {
        known[p] = rv;
    }
    return rv;
}


//! Calls @a f with each socket of the type in the system's socket table that is bound to a port and not connected
/** The table is the one that \c netstat reads (\c net.inet.tcp.pcblist64 or \c net.inet.udp.pcblist64);
    macOS can restrict which sockets appear in the returned snapshot.

    @param socktype the socket type, \c SOCK_STREAM or \c SOCK_DGRAM
    @param f called with each socket
    @param xsink if given, the scan is a cancellation point, checked at the first record of the table and at every
    100th one: when the thread is cancelled or its program interrupted, the exception is raised in it and -2 is
    returned

    @return 0 if the table was read, -1 if not, -2 if the scan was cancelled; @a f may have been called for a part of
    the table if not 0
*/
template <typename F>
static int qore_socket_for_each_bound_socket(int socktype, F&& f, ExceptionSink* xsink) {
    static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
        "the length of a record of the socket table is read from the low 32 bits of its first field");
    bool tcp = socktype == SOCK_STREAM;
    const char* name = tcp ? "net.inet.tcp.pcblist64" : "net.inet.udp.pcblist64";
    std::vector<char> buf;
    size_t len = 0;
    for (unsigned i = 0; ; ++i) {
        if (sysctlbyname(name, nullptr, &len, nullptr, 0)) {
            return -1;
        }
        // room for sockets created after the size is read
        len += len / 8 + 4096;
        buf.resize(len);
        if (!sysctlbyname(name, buf.data(), &len, nullptr, 0)) {
            break;
        }
        if (errno != ENOMEM || i == 3) {
            return -1;
        }
    }
    struct xinpgen gen;
    if (len < sizeof(gen)) {
        return -1;
    }
    memcpy(&gen, buf.data(), sizeof(gen));
    size_t record_size = tcp ? sizeof(struct xtcpcb64) : sizeof(struct xinpcb64);
#ifdef DEBUG
    // a test emulates a table that lists only the sockets of this process
    std::unique_ptr<std::unordered_set<uint64_t>> own_ids;
    if (qore_socket_test_scope & QORE_SOCKET_TEST_FILTERED_TABLE) {
        own_ids = std::make_unique<std::unordered_set<uint64_t>>();
        qore_socket_own_socket_ids(*own_ids);
    }
#endif
    size_t cancel_check = 0;
    for (size_t pos = gen.xig_len; pos + sizeof(uint32_t) <= len; ) {
        if (xsink && !(cancel_check++ % 100) && qore_check_cancel(xsink, "reading the system's socket table")) {
            return -2;
        }
        uint32_t record_len;
        memcpy(&record_len, buf.data() + pos, sizeof(record_len));
        if (record_len <= sizeof(struct xinpgen)) {
            // the generation record that ends the table
            return 0;
        }
        if (record_len < record_size || pos + record_len > len) {
            return -1;
        }
        struct xinpcb64 inp;
        int state = -1;
        if (tcp) {
            struct xtcpcb64 record;
            memcpy(&record, buf.data() + pos, sizeof(record));
            inp = record.xt_inpcb;
            state = record.t_state;
        } else {
            memcpy(&inp, buf.data() + pos, sizeof(inp));
        }
        pos += record_len;
        QoreSocketTableEntry e;
        e.port = ntohs(inp.inp_lport);
        if (!e.port || inp.inp_fport) {
            continue;
        }
        if (inp.inp_vflag & INP_IPV6) {
            e.addrs.setIpv6(inp.inp_dependladdr.inp6_local, inp.inp_flags & IN6P_IPV6_V6ONLY);
        } else if (inp.inp_vflag & INP_IPV4) {
            e.addrs.setIpv4(inp.inp_dependladdr.inp46_local.ia46_addr4);
        } else {
            continue;
        }
        e.options = inp.xi_socket.so_options;
        e.listening = tcp && (state == TCPS_LISTEN || (e.options & SO_ACCEPTCONN));
        e.uid = inp.xi_socket.so_uid;
#ifdef DEBUG
        if (own_ids && !own_ids->count(inp.xi_socket.xso_so)) {
            continue;
        }
#endif
        f(static_cast<const QoreSocketTableEntry&>(e));
    }
    // the table has no end record
    return -1;
}

//! Calls @a f with each socket of the type in the accessible process descriptors that is bound and not connected
/** macOS can return a successful but filtered pcblist64 snapshot. The public libproc interface can
    still describe accessible process descriptors. As with the system table, exited processes, closed descriptors,
    and processes whose metadata is not accessible are skipped; no descriptor is opened or changed.

    @param socktype the socket type, \c SOCK_STREAM or \c SOCK_DGRAM
    @param port the port of the sockets to report, or 0 for the sockets on any port; the owner of a socket
    (QoreSocketTableEntry::uid) is only determined when a port is given, and is no user otherwise
    @param f called with each socket; returns true to end the scan
    @param xsink if given, the scan is a cancellation point

    @return 1 if @a f ended the scan, 0 otherwise, -1 if cancellation was raised in @a xsink
*/
template <typename F>
static int qore_socket_for_each_process_socket(int socktype, int port, F&& f, ExceptionSink* xsink) {
#ifdef DEBUG
    ++qore_socket_descriptor_scans;
    // a test limits the scan to this process and its descendants
    const bool own_tree = qore_socket_test_scope & QORE_SOCKET_TEST_OWN_TREE;
    const pid_t self = getpid();
    std::unordered_map<pid_t, bool> descendants;
#endif
    int bytes = proc_listpids(PROC_ALL_PIDS, 0, nullptr, 0);
    if (bytes <= 0 || bytes > INT_MAX - 4096) {
        return 0;
    }
    std::vector<pid_t> pids((bytes + 4096) / sizeof(pid_t));
    bytes = proc_listpids(PROC_ALL_PIDS, 0, pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
    if (bytes <= 0) {
        return 0;
    }
    size_t count = std::min(pids.size(), static_cast<size_t>(bytes) / sizeof(pid_t));
    std::vector<proc_fdinfo> fds;
    size_t checks = 0;
    auto cancelled = [&]() {
        return xsink && !(checks++ % 10)
            && qore_check_cancel(xsink, "checking process socket descriptors");
    };
    for (size_t i = 0; i < count; ++i) {
        if (cancelled()) {
            return -1;
        }
        if (pids[i] <= 0) {
            continue;
        }
#ifdef DEBUG
        if (own_tree && !qore_socket_is_descendant(pids[i], self, descendants)) {
            continue;
        }
#endif
        int needed = proc_pidinfo(pids[i], PROC_PIDLISTFDS, 0, nullptr, 0);
        if (needed <= 0 || needed > INT_MAX - 4096) {
            continue;
        }
        fds.resize((needed + 4096) / sizeof(proc_fdinfo));
        int got = proc_pidinfo(pids[i], PROC_PIDLISTFDS, 0, fds.data(),
            static_cast<int>(fds.size() * sizeof(proc_fdinfo)));
        if (got <= 0) {
            continue;
        }
        size_t fd_count = std::min(fds.size(), static_cast<size_t>(got) / sizeof(proc_fdinfo));
        // the effective user of the process, read when a socket's description has no owner (see below)
        bool have_process_uid = false;
        uid_t process_uid = static_cast<uid_t>(-1);
        for (size_t j = 0; j < fd_count; ++j) {
            if (cancelled()) {
                return -1;
            }
            if (fds[j].proc_fdtype != PROX_FDTYPE_SOCKET) {
                continue;
            }
            socket_fdinfo info;
            if (proc_pidfdinfo(pids[i], fds[j].proc_fd, PROC_PIDFDSOCKETINFO, &info, sizeof(info))
                    != sizeof(info)) {
                continue;
            }
            const socket_info& socket = info.psi;
            if (socket.soi_type != socktype || (socket.soi_family != AF_INET && socket.soi_family != AF_INET6)) {
                continue;
            }
            bool tcp = socktype == SOCK_STREAM;
            if (socket.soi_kind != (tcp ? SOCKINFO_TCP : SOCKINFO_IN)) {
                continue;
            }
            const in_sockinfo& inp = tcp ? socket.soi_proto.pri_tcp.tcpsi_ini : socket.soi_proto.pri_in;
            int lport = ntohs(static_cast<uint16_t>(inp.insi_lport));
            if (!lport || (port && lport != port) || inp.insi_fport) {
                continue;
            }
            QoreSocketTableEntry entry;
            entry.port = lport;
            entry.pid = pids[i];
            if (inp.insi_vflag & INI_IPV6) {
                entry.addrs.setIpv6(inp.insi_laddr.ina_6, inp.insi_flags & IN6P_IPV6_V6ONLY);
            } else if (inp.insi_vflag & INI_IPV4) {
                entry.addrs.setIpv4(inp.insi_laddr.ina_46.i46a_addr4);
            } else {
                continue;
            }
            entry.options = socket.soi_options;
            entry.listening = tcp && (socket.soi_proto.pri_tcp.tcpsi_state == TSI_S_LISTEN
                || (entry.options & SO_ACCEPTCONN));
            // The owner of the socket is in its stat information, which macOS 27 leaves empty in the description
            // (all of soi_stat is zero, while fstat() of the socket reports its owner): an empty one has no file
            // type in vst_mode, and the owner is then taken to be the effective user of the process, the creator of
            // the socket unless the process changed its user or was given the descriptor.  If that cannot be read,
            // the socket belongs to no user, so it does not share the port by SO_REUSEPORT.
            if (socket.soi_stat.vst_mode) {
                entry.uid = socket.soi_stat.vst_uid;
            } else if (port) {
                if (!have_process_uid) {
                    have_process_uid = true;
                    struct proc_bsdinfo bsd_info;
                    if (proc_pidinfo(pids[i], PROC_PIDTBSDINFO, 0, &bsd_info, sizeof(bsd_info))
                            == static_cast<int>(sizeof(bsd_info))) {
                        process_uid = bsd_info.pbi_uid;
                    }
                }
                entry.uid = process_uid;
            } else {
                entry.uid = static_cast<uid_t>(-1);
            }
            if (f(static_cast<const QoreSocketTableEntry&>(entry))) {
                return 1;
            }
        }
    }
    return 0;
}

//! Whether the system's socket table of a socket type lists the sockets of the accessible process descriptors
/** 0 or less: not known yet, the number of comparisons that could not tell (see
    qore_socket_table_lists_process_sockets()); 1: it does; QORE_SOCKET_TABLE_OMITS: it can omit some.  Index 0 is
    for \c SOCK_STREAM, 1 for \c SOCK_DGRAM.
*/
static std::atomic<int> qore_socket_table_lists_sockets[2] = {{0}, {0}};
//! the state of qore_socket_table_lists_sockets of a table that can omit sockets
static constexpr int QORE_SOCKET_TABLE_OMITS = -1000;
//! the number of checks whose comparison cannot tell after which the next check takes a table to omit sockets
static constexpr int QORE_SOCKET_TABLE_MAX_UNDECIDED = 3;
//! the maximum number of comparisons of the table with the process descriptors in one check
/** A comparison that finds a socket of the descriptors missing from the table is repeated, up to this number of
    comparisons in all; if every one of them finds a socket missing, the table is taken to omit sockets in that check
    (see qore_socket_table_lists_process_sockets()).
*/
static constexpr unsigned QORE_SOCKET_TABLE_MAX_COMPARISONS = 3;

//! Returns 1 if the system's socket table lists every socket of the type that the process descriptors show
/** The table that \c netstat reads is filtered by macOS for some processes; whether it is, is a property of the
    process, not of a port.  The first check of a socket type therefore compares the sockets of the accessible process
    descriptors that are bound and not connected with the table: if the table lists all of them, including at least
    one socket of a process that is not this process or one of its descendants (for a process whose table it filters,
    such as a program that another program started, macOS 27 lists only the sockets that the process created, which
    its children can hold too, by fork(), and the descriptors show them in the children as well), the table alone is
    the answer of every check, and the descriptors, whose scan costs a system call for every process and for every
    socket descriptor, are not scanned again.  A socket that is bound, connected or closed between the two snapshots
    can explain a socket missing from the table, so a comparison that finds one missing is repeated, up to
    QORE_SOCKET_TABLE_MAX_COMPARISONS comparisons in all, before the table is taken to omit sockets in that check;
    every check then scans the descriptors.  A comparison that finds no such socket of another process, or for which a
    snapshot cannot be read, cannot tell: the check decides nothing and is counted, per socket type, and once
    QORE_SOCKET_TABLE_MAX_UNDECIDED checks have been counted, the next check takes the table to omit sockets.

    @return 1 if the table lists the sockets of the descriptors, 0 if it omits some or the outcome is not known, -1 if
    cancellation was raised in @a xsink
*/
static int qore_socket_table_lists_process_sockets(int socktype, ExceptionSink* xsink) {
    std::atomic<int>& state = qore_socket_table_lists_sockets[socktype == SOCK_STREAM ? 0 : 1];
    int known = state.load(std::memory_order_acquire);
    if (known == 1) {
        return 1;
    }
    if (known == QORE_SOCKET_TABLE_OMITS) {
        return 0;
    }
    if (-known >= QORE_SOCKET_TABLE_MAX_UNDECIDED) {
        state.store(QORE_SOCKET_TABLE_OMITS, std::memory_order_release);
        return 0;
    }
    const pid_t self = getpid();
    // whether each process found is this process or one of its descendants, which can hold sockets that this process
    // created, by fork()
    std::unordered_map<pid_t, bool> descendants;
    auto is_descendant = [&](pid_t pid) {
        return qore_socket_is_descendant(pid, self, descendants);
    };
    // set when every comparison found a socket of the descriptors missing from the table
    bool omits = true;
    for (unsigned attempt = 0; attempt < QORE_SOCKET_TABLE_MAX_COMPARISONS; ++attempt) {
        std::vector<QoreSocketTableEntry> process_sockets;
        int rc = qore_socket_for_each_process_socket(socktype, 0, [&](const QoreSocketTableEntry& e) {
            process_sockets.push_back(e);
            return false;
        }, xsink);
        if (rc < 0) {
            return -1;
        }
        // the table, taken after the descriptors, by port
        std::unordered_multimap<int, QoreSocketServedAddrs> table;
        rc = qore_socket_for_each_bound_socket(socktype, [&](const QoreSocketTableEntry& e) {
            table.emplace(e.port, e.addrs);
        }, xsink);
        if (rc == -2) {
            return -1;
        }
        if (rc) {
            // the table cannot be read: this comparison cannot tell
            omits = false;
            break;
        }
        bool missing = false;
        // a socket of a process that is not this process or one of its descendants in both: without one, a table
        // that only lists the sockets that this process created could not be told from a complete one; a descendant
        // can hold the sockets of this process that it inherited
        bool other_process = false;
        size_t count = 0;
        for (const QoreSocketTableEntry& e : process_sockets) {
            if (xsink && ++count % 100 == 0 && qore_check_cancel(xsink, "comparing sockets with the socket table")) {
                return -1;
            }
            auto range = table.equal_range(e.port);
            missing = std::none_of(range.first, range.second,
                [&e](const std::pair<const int, QoreSocketServedAddrs>& t) {
                    return t.second.sameAs(e.addrs);
                });
            if (missing) {
                break;
            }
            if (!other_process && !is_descendant(e.pid)) {
                other_process = true;
            }
        }
        if (missing) {
            continue;
        }
        if (other_process) {
            state.store(1, std::memory_order_release);
            return 1;
        }
        // nothing to compare with
        omits = false;
        break;
    }
    if (omits) {
        state.store(QORE_SOCKET_TABLE_OMITS, std::memory_order_release);
    } else {
        // this comparison could not tell; another thread may have decided meanwhile
        int expected = known;
        state.compare_exchange_strong(expected, known - 1, std::memory_order_acq_rel);
    }
    return 0;
}

#ifdef DEBUG
// documented in qore_socket_private.h
size_t qore_socket_descriptor_scan_count() {
    return qore_socket_descriptor_scans;
}

// documented in qore_socket_private.h
int qore_socket_port_check_test_scope(int flags) {
    int rv = qore_socket_test_scope;
    qore_socket_test_scope = flags;
    return rv;
}

// documented in qore_socket_private.h
int qore_socket_table_check_mode(int socktype) {
    int state = qore_socket_table_lists_sockets[socktype == SOCK_STREAM ? 0 : 1].load(std::memory_order_acquire);
    return state == 1 ? 1 : (state == QORE_SOCKET_TABLE_OMITS ? -1 : 0);
}

// documented in qore_socket_private.h
int qore_socket_table_check_exchange(int socktype, int state) {
    return qore_socket_table_lists_sockets[socktype == SOCK_STREAM ? 0 : 1].exchange(state, std::memory_order_acq_rel);
}
#endif

//! Checks process socket descriptors when the system table omits sockets owned by other processes.
/** @return 1 on a matching socket, 0 otherwise, -1 if cancellation was raised in @a xsink
*/
template <typename F>
static int qore_socket_process_port_held(int socktype, int port, F&& matches, ExceptionSink* xsink) {
    return qore_socket_for_each_process_socket(socktype, port, std::forward<F>(matches), xsink);
}

//! Returns true if a socket option that is a flag is set on the socket
static bool qore_socket_has_flag(int sock, int level, int option) {
    int value = 0;
    socklen_t len = sizeof(value);
    return !getsockopt(sock, level, option, &value, &len) && value;
}

//! Returns true if another socket holds the port on an address that the socket also serves
/** Two sockets that serve an address in common share its port if both reuse the port and belong to the same user,
    and, if @a reuse_shares is true, as on Linux, if both reuse the address and the other one does not listen.
    Connections, including those in \c TIME_WAIT, are not considered.  The sockets in a part of the socket table that
    cannot be read are not found; if no part can be read, the port is not held.

    @param socktype the socket type, \c SOCK_STREAM or \c SOCK_DGRAM
    @param ours the addresses that the socket serves
    @param port the port
    @param sock the socket, whose \c SO_REUSEADDR and \c SO_REUSEPORT options are checked
    @param reuse_shares true if two sockets that reuse the address share the port while the other one does not listen
    @param at_listen true when the socket is about to listen: the sockets on the same addresses, which are the socket
    itself and other sockets that reuse the port with it, are then not considered
    @param xsink if given, the scan of the socket table is a cancellation point (see
    qore_socket_for_each_bound_socket())

    @return 1 if another socket holds the port, 0 if not, -1 if the scan was cancelled, in which case the exception
    has been raised in @a xsink
*/
static int qore_socket_port_held(int socktype, const QoreSocketServedAddrs& ours, int port, int sock,
        bool reuse_shares, bool at_listen, ExceptionSink* xsink) {
    bool reuse = qore_socket_has_flag(sock, SOL_SOCKET, SO_REUSEADDR);
    bool reuseport = qore_socket_has_flag(sock, SOL_SOCKET, SO_REUSEPORT);
    uid_t uid = geteuid();
    bool held = false;
    auto matches = [&](const QoreSocketTableEntry& e) {
        if (e.port != port || !e.addrs.overlaps(ours) || (at_listen && e.addrs.sameAs(ours))) {
            return false;
        }
        return !((reuse_shares && reuse && (e.options & SO_REUSEADDR) && !e.listening)
            || (reuseport && (e.options & SO_REUSEPORT) && e.uid == uid));
    };
    try {
        int rc = qore_socket_for_each_bound_socket(socktype, [&](const QoreSocketTableEntry& e) {
            held = held || matches(e);
        }, xsink);
        if (rc == -2) {
            return -1;
        }
        if (!held) {
            // the descriptors are scanned only if the table can omit a socket that holds the port
            int lists = qore_socket_table_lists_process_sockets(socktype, xsink);
            if (lists < 0) {
                return -1;
            }
            if (!lists) {
                return qore_socket_process_port_held(socktype, port, matches, xsink);
            }
        }
    } catch (std::bad_alloc&) {
        // No complete snapshot could be allocated; retain any match already found.
    }
    return held ? 1 : 0;
}

//! Returns true if a bind of a specific address with SO_REUSEADDR is refused because a socket holds the port
/** macOS allows a socket that reuses the address to bind a specific address of a port that another socket of the
    same user holds on a wildcard address, and the socket then receives the clients of that address instead.  Linux
    refuses the bind if the other socket listens or does not reuse the address, and so does this function for a
    datagram socket.  A stream socket is refused the port on macOS whenever another socket holds it on the wildcard
    address: a connection request to the specific address reaches the socket bound there, also if it does not listen,
    in which case the request is dropped, while Linux gives it to the socket that listens.  A bind without
    SO_REUSEADDR is refused by macOS itself, and a system-assigned port is never one that a socket on a wildcard
    address holds.

    @return 1 if the bind is refused, 0 if not, -1 if the scan of the socket table was cancelled, in which case the
    exception has been raised in @a xsink (see qore_socket_for_each_bound_socket())
*/
static int qore_socket_bind_specific_refused(int sock, const struct sockaddr* addr, int socktype,
        ExceptionSink* xsink) {
    int port = q_get_port_from_addr(addr);
    if (port <= 0 || !qore_socket_has_flag(sock, SOL_SOCKET, SO_REUSEADDR)) {
        return 0;
    }
    QoreSocketServedAddrs ours;
    if (!ours.set(addr, qore_socket_has_flag(sock, IPPROTO_IPV6, IPV6_V6ONLY)) || ours.isWildcard()) {
        return 0;
    }
    return qore_socket_port_held(socktype, ours, port, sock, socktype != SOCK_STREAM, false, xsink);
}

//! Returns true if a listen of the TCP socket is refused because another socket holds its port
/** Of two sockets that reuse the address and serve an address in common, and that are bound but not listening, macOS
    allows both to listen, and the one on the more specific address receives the clients of that address.  Linux
    refuses the listen of the second one.

    @return 1 if the listen is refused, 0 if not, -1 if the scan of the socket table was cancelled, in which case
    the exception has been raised in @a xsink (see qore_socket_for_each_bound_socket())
*/
static int qore_socket_listen_refused(int sock, ExceptionSink* xsink) {
    int type = 0;
    socklen_t len = sizeof(type);
    if (getsockopt(sock, SOL_SOCKET, SO_TYPE, &type, &len) || type != SOCK_STREAM) {
        return 0;
    }
    struct sockaddr_storage addr;
    len = sizeof(addr);
    if (getsockname(sock, reinterpret_cast<struct sockaddr*>(&addr), &len)) {
        return 0;
    }
    int port = q_get_port_from_addr(reinterpret_cast<const struct sockaddr*>(&addr));
    QoreSocketServedAddrs ours;
    if (port <= 0 || !ours.set(reinterpret_cast<const struct sockaddr*>(&addr),
            qore_socket_has_flag(sock, IPPROTO_IPV6, IPV6_V6ONLY))) {
        return 0;
    }
    return qore_socket_port_held(SOCK_STREAM, ours, port, sock, true, true, xsink);
}
#endif

int qore_socket_bind_unshadowed(int sock, const struct sockaddr* addr, size_t addrlen, int socktype,
        QoreSandboxManager* sandbox_manager, ExceptionSink* xsink) {
#ifdef DARWIN
    if (socktype == SOCK_STREAM || socktype == SOCK_DGRAM) {
        if (qore_socket_bind_serves_ipv4_wildcard(sock, addr)) {
            int port = q_get_port_from_addr(addr);
            if (port > 0) {
                // the probes bind the port for a moment, so a concurrent bind of the port can be refused because of
                // them; they are not made for an IPv4 socket that does not reuse the address, which macOS itself
                // refuses a port that any socket uses
                bool reuseport = qore_socket_has_flag(sock, SOL_SOCKET, SO_REUSEPORT);
                if ((addr->sa_family != AF_INET || qore_socket_has_flag(sock, SOL_SOCKET, SO_REUSEADDR))
                    && (qore_socket_ipv4_port_used(socktype, INADDR_ANY, port, reuseport, sandbox_manager)
                        || qore_socket_ipv4_port_used(socktype, INADDR_LOOPBACK, port, reuseport,
                            sandbox_manager))) {
                    sock_set_raw_error(EADDRINUSE);
                    return QORE_SOCKET_ERROR;
                }
            } else if (addr->sa_family == AF_INET6) {
                return qore_socket_bind_ipv4_free_port(sock, addr, addrlen, socktype, sandbox_manager);
            }
        } else if (int refused = qore_socket_bind_specific_refused(sock, addr, socktype, xsink)) {
            sock_set_raw_error(refused < 0 ? ECANCELED : EADDRINUSE);
            return QORE_SOCKET_ERROR;
        }
    }
#endif
    return ::bind(sock, addr, addrlen);
}

int qore_socket_listen_unshadowed(int sock, int backlog, ExceptionSink* xsink) {
#ifdef DARWIN
    if (int refused = qore_socket_listen_refused(sock, xsink)) {
        sock_set_raw_error(refused < 0 ? ECANCELED : EADDRINUSE);
        return QORE_SOCKET_ERROR;
    }
#endif
    return ::listen(sock, backlog);
}

#ifdef DARWIN
//! The time a reservation waits for the connection that holds its port to arrive, in milliseconds
static constexpr int QORE_BIND_RESERVATION_CONNECT_TIMEOUT_MS = 1000;

//! Holds the port of a socket bound to an address by a connection to it, so that a connection to the port is refused
/** macOS drops a connection request to a socket that is bound but not listening instead of refusing it, so a client
    that tries the address first would wait for its connect timeout.  The socket listens, a socket of this function
    connects to it, and the listening socket is no longer needed once the connection is accepted: the connection holds
    the port, a connection request to the port finds no listening socket and is refused at once, and a bind of the
    port without SO_REUSEADDR is refused (with SO_REUSEADDR, macOS allows a bind by a program of the same user).  Both
    ends close with an abortive close, so a released reservation leaves no connection in TIME_WAIT on the port.
    The connection is made only to the socket that this function bound, so it needs no network sandbox check.

    @param lfd the socket bound to the address, which the caller closes in any case
    @param family the address family
    @param addr the bound address
    @param addrlen the length of @a addr
    @param held the two ends of the connection holding the port, if 0 is returned; the caller owns them

    @return 0 if the connection holds the port, -1 if not, in which case no descriptor is added to @a held; @a lfd
    may then listen, so it must not hold the port
*/
static int qore_socket_hold_port_by_connection(int lfd, int family, const struct sockaddr* addr, socklen_t addrlen,
        std::vector<int>& held) {
    if (::listen(lfd, 1) == QORE_SOCKET_ERROR) {
        return -1;
    }
    int cfd = qore_socket_cloexec_internal(family, SOCK_STREAM, 0);
    if (cfd == QORE_INVALID_SOCKET) {
        return -1;
    }
    struct Closer {
        int& fd;
        ~Closer() {
            if (fd != QORE_INVALID_SOCKET) {
                qore_socket_private::closeDescriptor(fd);
            }
        }
    } cfd_closer{cfd};
    // the connect is completed by the system, as the socket listens on a local address; it is not waited for here
    int flags = fcntl(cfd, F_GETFL);
    if (flags == -1 || fcntl(cfd, F_SETFL, flags | O_NONBLOCK) == -1) {
        return -1;
    }
    if (::connect(cfd, addr, addrlen) == QORE_SOCKET_ERROR && sock_get_raw_error() != EINPROGRESS) {
        return -1;
    }
    struct pollfd pfd = {lfd, POLLIN, 0};
    int rc;
    do {
        rc = ::poll(&pfd, 1, QORE_BIND_RESERVATION_CONNECT_TIMEOUT_MS);
    } while (rc == -1 && sock_get_raw_error() == EINTR);
    if (rc <= 0 || !(pfd.revents & POLLIN)) {
        return -1;
    }
    // reserved before the accept, so that adding the descriptors cannot fail (the caller reserves it in advance)
    held.reserve(held.size() + 2);
    int afd = qore_accept_cloexec_internal(lfd, nullptr, nullptr);
    if (afd == QORE_INVALID_SOCKET) {
        return -1;
    }
    struct linger l = {1, 0};
    setsockopt(afd, SOL_SOCKET, SO_LINGER, &l, sizeof(l));
    setsockopt(cfd, SOL_SOCKET, SO_LINGER, &l, sizeof(l));
    held.push_back(afd);
    held.push_back(cfd);
    cfd = QORE_INVALID_SOCKET;
    return 0;
}
#endif

//! Returns a socket bound to the given address of a bind-name reservation, or QORE_INVALID_SOCKET with @a err set
/** The socket is bound without SO_REUSEADDR, so that no other socket can bind the port on the address while it is
    held, and an IPv6 socket holds only its IPv6 address.
*/
static int qore_socket_bind_reservation(const SocketResolvedAddrInfo& ai, const struct sockaddr_storage& addr,
        int& err) {
    int fd = qore_socket_cloexec_internal(ai.family, ai.socktype, ai.protocol);
    if (fd == QORE_INVALID_SOCKET) {
        err = sock_get_raw_error();
        return QORE_INVALID_SOCKET;
    }
#ifdef IPV6_V6ONLY
    if (ai.family == AF_INET6) {
        // only the IPv6 address itself is held, not the IPv4 address that a dual-stack socket would also hold
        int opt = 1;
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, (SETSOCKOPT_ARG_4)&opt, sizeof(int));
    }
#endif
    if (::bind(fd, reinterpret_cast<const struct sockaddr*>(&addr), ai.addrlen) == QORE_SOCKET_ERROR) {
        err = sock_get_raw_error();
        qore_socket_private::closeDescriptor(fd);
        return QORE_INVALID_SOCKET;
    }
    return fd;
}

//! Holds the port of a TCP socket bound to one address of a name on the name's addresses in other address families
/** A client that connects to the name tries the name's addresses in turn (IPv6 first, RFC 8305), and a port number
    is allocated per address family, so another listener with the same port number on an address of another family
    would receive the connection instead of the bound socket.  The port is held so that a connection to it is refused,
    and the client falls back to the address of the bound socket: by a socket bound to the address but not
    listening, which Linux refuses a connection to, and on macOS, which drops such a connection request instead, by
    a connection to the port (see qore_socket_hold_port_by_connection()).

    @param addrs the addresses of the name
    @param bound_family the address family of the bound address
    @param port the bound port
    @param sandbox_manager the sandbox manager checking binds, if any
    @param fds the reserving sockets; the caller owns them

    @return 0 if the port is held on every address of another family that can be bound, -1 if the port is in use on
    one of them, in which case no socket is left in @a fds
*/
static int qore_socket_reserve_bind_port(const std::vector<SocketResolvedAddrInfo>& addrs, int bound_family,
        int port, QoreSandboxManager* sandbox_manager, std::vector<int>& fds) {
    assert(fds.empty());
    // reserved before any socket is created, so that adding a descriptor cannot fail; on macOS a connection holds
    // the port with two descriptors
    fds.reserve(addrs.size() * 2);
    for (size_t i = 0, e = addrs.size(); i < e; ++i) {
        const SocketResolvedAddrInfo& ai = addrs[i];
        if (ai.family == bound_family || ai.socktype != SOCK_STREAM
                || (ai.family != AF_INET && ai.family != AF_INET6)) {
            continue;
        }
        struct sockaddr_storage addr = ai.addr;
        if (ai.family == AF_INET) {
            reinterpret_cast<struct sockaddr_in*>(&addr)->sin_port = htons(port);
        } else {
            reinterpret_cast<struct sockaddr_in6*>(&addr)->sin6_port = htons(port);
        }
        if (sandbox_manager) {
            ExceptionSink check_xsink;
            if (!sandbox_manager->checkNetworkBind(reinterpret_cast<const struct sockaddr*>(&addr), ai.addrlen,
                    qore_socket_sandbox_proto(ai.family, ai.socktype), &check_xsink)) {
                check_xsink.clear();
                continue;
            }
        }
        int err = 0;
        int fd = qore_socket_bind_reservation(ai, addr, err);
        if (fd == QORE_INVALID_SOCKET) {
#ifdef _Q_WINDOWS
            bool in_use = err == WSAEADDRINUSE;
#else
            bool in_use = err == EADDRINUSE;
#endif
            if (in_use) {
                for (int rfd : fds) {
                    qore_socket_private::closeDescriptor(rfd);
                }
                fds.clear();
                return -1;
            }
            // an address that cannot be bound, such as an IPv6 address on a system without IPv6, needs no reservation
            continue;
        }
#ifdef DARWIN
        // the connection holds the port; the bound socket is closed in any case, as it may listen
        int rc = qore_socket_hold_port_by_connection(fd, ai.family, reinterpret_cast<const struct sockaddr*>(&addr),
            static_cast<socklen_t>(ai.addrlen), fds);
        qore_socket_private::closeDescriptor(fd);
        if (!rc) {
            continue;
        }
        // without the connection, the port is held as on other systems, by a socket that is bound but not
        // listening, although a connection request to it then times out instead of being refused
        fd = qore_socket_bind_reservation(ai, addr, err);
        if (fd == QORE_INVALID_SOCKET) {
            continue;
        }
#endif
        fds.push_back(fd);
    }
    return 0;
}

//! Holds the port of a TCP socket bound to a name on the name's addresses in other address families
/** See qore_socket_reserve_bind_port().  If the socket's ephemeral port is in use in another address family, a
    socket bound to another ephemeral port of the same address replaces the socket's descriptor; each rejected port
    stays bound until a port is found, so that it is not allocated again.  A port given by the caller is kept even if
    it is in use in another address family, and so is the socket's port if no other ephemeral port can be bound or
    every port tried is in use.

    @param priv the socket, bound to @a bound_ai and not yet used otherwise
    @param addrs the addresses of the name in all address families
    @param bound_ai the bound address
    @param ephemeral true if the port was assigned by the system
    @param reuseaddr the reuse address option of the bind
    @param sandbox_manager the sandbox manager checking binds, if any
*/
static void qore_socket_bind_reserve_port(qore_socket_private* priv, const std::vector<SocketResolvedAddrInfo>& addrs,
        const SocketResolvedAddrInfo& bound_ai, bool ephemeral, bool reuseaddr, QoreSandboxManager* sandbox_manager) {
    if (priv->sock == QORE_INVALID_SOCKET || priv->port <= 0) {
        return;
    }
    std::vector<int> fds;
    if (!qore_socket_reserve_bind_port(addrs, bound_ai.family, priv->port, sandbox_manager, fds)) {
        priv->setBindReservations(std::move(fds));
        return;
    }
    if (!ephemeral) {
        return;
    }

    // sockets bound to rejected ephemeral ports, which keep the ports allocated until a port is found
    struct RejectedPorts {
        std::vector<int> fds;
        ~RejectedPorts() {
            for (int fd : fds) {
                qore_socket_private::closeDescriptor(fd);
            }
        }
    } rejected_ports;
    std::vector<int>& rejected = rejected_ports.fds;
    for (unsigned n = 1; n < QORE_BIND_RESERVATION_MAX_PORTS; ++n) {
        // it can become the socket's descriptor, which is non-blocking like every socket of the library
        int fd = qore_socket_cloexec_nonblock(bound_ai.family, bound_ai.socktype, bound_ai.protocol);
        if (fd == QORE_INVALID_SOCKET) {
            return;
        }
        rejected.push_back(fd);
        int opt = reuseaddr ? 1 : 0;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (SETSOCKOPT_ARG_4)&opt, sizeof(int));
        struct sockaddr_storage addr = bound_ai.addr;
        if (bound_ai.family == AF_INET) {
            reinterpret_cast<struct sockaddr_in*>(&addr)->sin_port = 0;
        } else {
            reinterpret_cast<struct sockaddr_in6*>(&addr)->sin6_port = 0;
        }
        socklen_t len = bound_ai.addrlen;
        if (::bind(fd, reinterpret_cast<const struct sockaddr*>(&addr), bound_ai.addrlen) == QORE_SOCKET_ERROR
                || getsockname(fd, reinterpret_cast<struct sockaddr*>(&addr), &len)) {
            return;
        }
        int port = q_get_port_from_addr(reinterpret_cast<const struct sockaddr*>(&addr));
        if (qore_socket_reserve_bind_port(addrs, bound_ai.family, port, sandbox_manager, fds)) {
            continue;
        }
        // the new socket replaces the socket's descriptor, which keeps its port allocated until this returns
        uint32_t old_generation;
        int old_fd = priv->getDescriptorGeneration(old_generation);
        bool close_old;
        if (!priv->replaceDescriptor(old_fd, fd, close_old, nullptr, nullptr, &old_generation)) {
            for (int rfd : fds) {
                qore_socket_private::closeDescriptor(rfd);
            }
            return;
        }
        if (close_old) {
            rejected.back() = old_fd;
        } else {
            // the socket owns the new descriptor, and the last use of the old one closes it
            rejected.pop_back();
        }
        priv->fd_nonblocking.store(true, std::memory_order_relaxed);
        priv->port = port;
        priv->setBindReservations(std::move(fds));
        return;
    }
}

//! Returns true if a socket bound to the name holds its port on the name's addresses in other address families
/** Only a TCP socket bound to a host name, not to an IP address; see qore_socket_reserve_bind_port().  A datagram
    sent to an address that is bound but never read would be lost instead of refused, so no port is held for other
    socket types.
*/
static bool qore_socket_bind_needs_reservation(bool has_name, const std::string& name, int socktype) {
    if (!has_name || name.empty() || socktype != SOCK_STREAM) {
        return false;
    }
    struct in6_addr a6;
    struct in_addr a4;
    return inet_pton(AF_INET, name.c_str(), &a4) != 1 && inet_pton(AF_INET6, name.c_str(), &a6) != 1;
}

//! Continues resolving a bound name in all address families to hold the bound port on its other addresses
/** A failure to resolve the name only means that no port is held, so it is not an error of the bind.

    @return true if the resolver must be polled again, false once it is done
*/
static bool qore_socket_bind_continue_reservation(qore_socket_private* priv,
        std::unique_ptr<QoreCaresAddrInfoResolver>& resolver, const SocketResolvedAddrInfo& bound_ai, bool ephemeral,
        bool reuseaddr, QoreSandboxManager* sandbox_manager) {
    assert(resolver);
    ExceptionSink resolve_xsink;
    int rrc = resolver->continuePoll(&resolve_xsink);
    if (rrc > 0 && !resolve_xsink) {
        return true;
    }
    if (!rrc && !resolve_xsink) {
        qore_socket_bind_reserve_port(priv, resolver->getAddresses(), bound_ai, ephemeral, reuseaddr,
            sandbox_manager);
    }
    resolve_xsink.clear();
    resolver.reset();
    return false;
}

static int qore_socket_bind_inet_resolved_direct(QoreSocket* s, const char* name, const char* service,
        bool reuseaddr, int family, int protocol, std::vector<SocketResolvedAddrInfo>& addrs,
        QoreSandboxManager* sandbox_manager, ExceptionSink* xsink, size_t* bound = nullptr,
        bool* ephemeral = nullptr) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    qore_socket_close_private_from_controller(priv);

    if (addrs.empty()) {
        // the name has no address: a definite answer, as for ARES_ENODATA
        xsink->raiseExceptionArg("QOREADDRINFO-GETINFO-ERROR", qore_cares_error_arg(ARES_ENODATA),
            "ares_getaddrinfo(node: '%s', service: '%s') returned no addresses", name ? name : "",
            service ? service : "");
        qore_socket_set_bind_no_address_error();
        return -1;
    }

    bool dual_stack = !name && family == AF_UNSPEC && qore_socket_add_dual_stack_wildcard(addrs);

    if (priv->hasEventQueue()) {
        for (auto& ai : addrs) {
            priv->do_resolved_event(reinterpret_cast<const struct sockaddr*>(&ai.addr));
        }
    }

    // try each address in order with a socket of its own family; a failed bind closes the socket.  An address that
    // the sandbox does not allow is never bound; the first denial is raised if no allowed address can be bound
    int en = 0;
    bool opened = false;
    ExceptionSink denied_xsink;
    for (size_t i = 0, e = addrs.size(); i < e; ++i) {
        SocketResolvedAddrInfo& ai = addrs[i];
        bool dual_stack_candidate = dual_stack && !i;
        if (sandbox_manager) {
            ExceptionSink check_xsink;
            if (!sandbox_manager->checkNetworkBind(reinterpret_cast<const struct sockaddr*>(&ai.addr), ai.addrlen,
                    qore_socket_sandbox_proto(ai.family, ai.socktype), &check_xsink)) {
                if (!denied_xsink) {
                    denied_xsink.assimilate(check_xsink);
                } else {
                    check_xsink.clear();
                }
                continue;
            }
        }
        if (priv->openINET(ai.family, ai.socktype, protocol)) {
            en = sock_get_raw_error();
            continue;
        }
        opened = true;
        // an IPv6 socket that cannot also serve IPv4 would not bind all interfaces; the IPv4 wildcard follows
        if (dual_stack_candidate && priv->setDualStack()) {
            en = sock_get_raw_error();
            priv->close();
            continue;
        }
#ifdef DEBUG
        if (ai.family == AF_INET6 && qore_dbg_socket_force_v6only.load(std::memory_order_relaxed)) {
            int on = 1;
            setsockopt(priv->sock, IPPROTO_IPV6, IPV6_V6ONLY, (SETSOCKOPT_ARG_4)&on, sizeof(on));
        }
#endif
        int prt = q_get_port_from_addr(reinterpret_cast<const struct sockaddr*>(&ai.addr));
        if (!priv->bindIntern(reinterpret_cast<struct sockaddr*>(&ai.addr), ai.addrlen, prt, reuseaddr,
                sandbox_manager, nullptr, xsink)) {
            // an allowed address was bound; a denial of another address is not an error
            denied_xsink.clear();
            if (bound) {
                *bound = i;
            }
            if (ephemeral) {
                *ephemeral = !prt;
            }
            return 0;
        }
        en = sock_get_raw_error();
        if (en == ECANCELED && *xsink) {
            // the bind was cancelled, and its exception has been raised; no other address is tried
            denied_xsink.clear();
            sock_set_raw_error(en);
            return -1;
        }
        // only a system without IPv6 falls back to the IPv4 wildcard; any other error, such as a port in use in
        // either address family, means that the port cannot be bound on all interfaces
        if (dual_stack_candidate && !qore_socket_ipv6_unavailable(en)) {
            break;
        }
    }

    if (denied_xsink && !en) {
        // every candidate was denied by the sandbox
        xsink->assimilate(denied_xsink);
        qore_socket_set_sandbox_denied_error();
        return -1;
    }
    denied_xsink.clear();
    if (!opened) {
        qore_socket_error_intern(en, xsink, "SOCKET-BINDINET-ERROR", "error opening socket for bind", 0, name,
            service);
    } else {
        qore_socket_error_intern(en, xsink, "SOCKET-BIND-ERROR", "error binding on socket", 0, name, service);
    }
    // the error of the last candidate is the error of the bind
    sock_set_raw_error(en);
    return -1;
}

QoreSocketControllerSetupPollOperation::~QoreSocketControllerSetupPollOperation() = default;

QoreHashNode* QoreSocketControllerSetupPollOperation::getResolverPollInfo(ExceptionSink* xsink) const {
    std::vector<std::pair<int, int>> extra_fds;
    resolver->getExtraFds(extra_fds);
    QoreHashNode* rv = getSocketPollInfoHash(xsink, 0, extra_fds);
    if (*xsink) {
        return nullptr;
    }
    int poll_timeout_ms = resolver->getPollTimeoutMs();
    rv->setKeyValue("poll_timeout_ms", poll_timeout_ms >= 0 ? poll_timeout_ms : 1, xsink);
    return rv;
}

QoreHashNode* QoreSocketControllerSetupPollOperation::continueBindInet(ExceptionSink* xsink) {
    if (!bind_inet_resolved) {
        if (!resolver) {
            qore_socket_private::get(*sock)->do_resolve_event(has_name ? name.c_str() : nullptr,
                has_service ? service.c_str() : nullptr);
            resolver = std::make_unique<QoreCaresAddrInfoResolver>(
                has_name ? name.c_str() : nullptr,
                has_service ? service.c_str() : nullptr,
                q_get_af(family), q_get_sock_type(socktype), protocol, AI_PASSIVE);
        }

        int rrc = resolver->continuePoll(xsink);
        if (*xsink || rrc < 0) {
            qore_socket_set_bind_no_address_error();
            done = true;
            return nullptr;
        }
        if (rrc) {
            return getResolverPollInfo(xsink);
        }

        bind_inet_addrs = resolver->getAddresses();
        resolver.reset();
        bind_inet_resolved = true;
    }

    if (!bind_inet_reserving) {
        size_t bound = 0;
        rc = qore_socket_bind_inet_resolved_direct(sock, has_name ? name.c_str() : nullptr,
            has_service ? service.c_str() : nullptr, reuseaddr, q_get_af(family), protocol, bind_inet_addrs,
            *sandbox_manager, xsink, &bound, &bind_inet_ephemeral);
        if (rc || !qore_socket_bind_needs_reservation(has_name, name, q_get_sock_type(socktype))) {
            done = true;
            return nullptr;
        }
        bind_inet_bound = bind_inet_addrs[bound];
        if (q_get_af(family) == AF_UNSPEC) {
            qore_socket_bind_reserve_port(qore_socket_private::get(*sock), bind_inet_addrs, bind_inet_bound,
                bind_inet_ephemeral, reuseaddr, *sandbox_manager);
            done = true;
            return nullptr;
        }
        // the name was resolved in one address family only; resolve it in all of them to hold the port
        bind_inet_reserving = true;
        resolver = std::make_unique<QoreCaresAddrInfoResolver>(name.c_str(), nullptr, AF_UNSPEC, SOCK_STREAM,
            protocol, AI_PASSIVE);
    }
    if (qore_socket_bind_continue_reservation(qore_socket_private::get(*sock), resolver, bind_inet_bound,
            bind_inet_ephemeral, reuseaddr, *sandbox_manager)) {
        return getResolverPollInfo(xsink);
    }
    done = true;
    return nullptr;
}

SocketSetupPollOperation::~SocketSetupPollOperation() = default;

QoreHashNode* SocketSetupPollOperation::getResolverPollInfo(ExceptionSink* xsink) const {
    std::vector<std::pair<int, int>> extra_fds;
    resolver->getExtraFds(extra_fds);
    QoreHashNode* rv = getSocketPollInfoHash(xsink, 0, extra_fds);
    if (*xsink) {
        return nullptr;
    }
    int poll_timeout_ms = resolver->getPollTimeoutMs();
    rv->setKeyValue("poll_timeout_ms", poll_timeout_ms >= 0 ? poll_timeout_ms : 1, xsink);
    return rv;
}

QoreHashNode* SocketSetupPollOperation::continueBindInet(ExceptionSink* xsink) {
    if (!bind_inet_resolved) {
        if (!resolver) {
            qore_socket_private::get(*sock->priv->socket)->do_resolve_event(has_name ? name.c_str() : nullptr,
                has_service ? service.c_str() : nullptr);
            resolver = std::make_unique<QoreCaresAddrInfoResolver>(
                has_name ? name.c_str() : nullptr,
                has_service ? service.c_str() : nullptr,
                q_get_af(family), q_get_sock_type(socktype), protocol, AI_PASSIVE);
        }

        int rrc = resolver->continuePoll(xsink);
        if (*xsink || rrc < 0) {
            qore_socket_set_bind_no_address_error();
            clearNonBlockLocked();
            done = true;
            return nullptr;
        }
        if (rrc) {
            return getResolverPollInfo(xsink);
        }

        bind_inet_addrs = resolver->getAddresses();
        resolver.reset();
        bind_inet_resolved = true;
    }

    if (!bind_inet_reserving) {
        size_t bound = 0;
        rc = qore_socket_bind_inet_resolved_direct(sock->priv->socket, has_name ? name.c_str() : nullptr,
            has_service ? service.c_str() : nullptr, reuseaddr, q_get_af(family), protocol, bind_inet_addrs,
            *sandbox_manager, xsink, &bound, &bind_inet_ephemeral);
        if (rc || !qore_socket_bind_needs_reservation(has_name, name, q_get_sock_type(socktype))) {
            clearNonBlockLocked();
            done = true;
            return nullptr;
        }
        bind_inet_bound = bind_inet_addrs[bound];
        if (q_get_af(family) == AF_UNSPEC) {
            qore_socket_bind_reserve_port(qore_socket_private::get(*sock->priv->socket), bind_inet_addrs,
                bind_inet_bound, bind_inet_ephemeral, reuseaddr, *sandbox_manager);
            clearNonBlockLocked();
            done = true;
            return nullptr;
        }
        // the name was resolved in one address family only; resolve it in all of them to hold the port
        bind_inet_reserving = true;
        resolver = std::make_unique<QoreCaresAddrInfoResolver>(name.c_str(), nullptr, AF_UNSPEC, SOCK_STREAM,
            protocol, AI_PASSIVE);
    }
    if (qore_socket_bind_continue_reservation(qore_socket_private::get(*sock->priv->socket), resolver,
            bind_inet_bound, bind_inet_ephemeral, reuseaddr, *sandbox_manager)) {
        return getResolverPollInfo(xsink);
    }
    clearNonBlockLocked();
    done = true;
    return nullptr;
}

static int qore_socket_bind_check_sandbox(QoreSandboxManager* sandbox_manager, const struct sockaddr* addr,
        int size, int socktype, ExceptionSink* xsink) {
    if (sandbox_manager && !sandbox_manager->checkNetworkBind(addr, size,
            qore_socket_sandbox_proto(addr->sa_family, socktype), xsink)) {
        qore_socket_set_sandbox_denied_error();
        return -1;
    }
    return 0;
}

int qore_socket_bind_descriptor_checked(int fd, const struct sockaddr* addr, int size, int sock_type,
        QoreSandboxManager* sandbox_manager, ExceptionSink* xsink) {
    if (qore_socket_bind_check_sandbox(sandbox_manager, addr, size, q_get_sock_type(sock_type), xsink)) {
        return -1;
    }
    if (qore_socket_bind_unshadowed(fd, addr, size, q_get_sock_type(sock_type), sandbox_manager, xsink)
            == QORE_SOCKET_ERROR) {
#ifdef _Q_WINDOWS
        // set errno from windows error
        sock_get_error();
#endif
        return -1;
    }
    return 0;
}

static int qore_socket_bind_sockaddr_direct(QoreSocket* s, const struct sockaddr* addr, int size,
        QoreSandboxManager* sandbox_manager, ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);

    if (qore_socket_bind_check_sandbox(sandbox_manager, addr, size, SOCK_STREAM, xsink)) {
        return -1;
    }

    // close if it's already been opened as an INET socket or with different parameters
    if (priv->sock != QORE_INVALID_SOCKET && (priv->sfamily != AF_INET || priv->stype != SOCK_STREAM
        || priv->sprot != 0))
        qore_socket_close_private_from_controller(priv);

    // try to open socket if necessary
    if (priv->sock == QORE_INVALID_SOCKET && priv->openINET())
        return -1;

    if (qore_socket_bind_unshadowed(priv->sock, addr, size, SOCK_STREAM, sandbox_manager, xsink)
            == QORE_SOCKET_ERROR) {
#ifdef _Q_WINDOWS
        // set errno from windows error
        sock_get_error();
#endif
        int bind_errno = errno;
        qore_socket_close_private_from_controller(priv);
        errno = bind_errno;
        return -1;
    }

    // set port number to unknown
    priv->port = -1;
    //printd(5, "QoreSocket::bind(interface, port) returning 0 (success)\n");
    return 0;
}

int qore_socket_bind_family_sockaddr_direct(QoreSocket* s, int family, const struct sockaddr* addr,
        int size, int sock_type, int protocol, QoreSandboxManager* sandbox_manager, ExceptionSink* xsink) {
    qore_socket_private* priv = qore_socket_private::get(*s);

    family = q_get_af(family);
    sock_type = q_get_sock_type(sock_type);

#ifndef _Q_WINDOWS
    // a UNIX socket address with a path names a file, which the file-system policy checks and pins (qore#7518); an
    // abstract address (Linux: the path starts with a NUL byte) names no file
    if (sandbox_manager && addr && addr->sa_family == AF_UNIX && size > (int)offsetof(struct sockaddr_un, sun_path)
            && reinterpret_cast<const struct sockaddr_un*>(addr)->sun_path[0]) {
        const struct sockaddr_un* sun = reinterpret_cast<const struct sockaddr_un*>(addr);
        size_t max = std::min((size_t)size - offsetof(struct sockaddr_un, sun_path), sizeof(sun->sun_path));
        std::string path(sun->sun_path, strnlen(sun->sun_path, max));
        return qore_socket_bind_unix_direct(s, path.c_str(), sock_type, protocol, sandbox_manager, xsink);
    }
#endif

    if (qore_socket_bind_check_sandbox(sandbox_manager, addr, size, sock_type, xsink)) {
        return -1;
    }

    // close if it's already been opened as an INET socket or with different parameters
    if (priv->sock != QORE_INVALID_SOCKET && (priv->sfamily != family || priv->stype != sock_type
        || priv->sprot != protocol))
        qore_socket_close_private_from_controller(priv);

    // try to open socket if necessary
    if (priv->sock == QORE_INVALID_SOCKET && priv->openINET(family, sock_type, protocol))
        return -1;

    if (qore_socket_bind_unshadowed(priv->sock, addr, size, sock_type, sandbox_manager, xsink)
            == QORE_SOCKET_ERROR) {
#ifdef _Q_WINDOWS
        // set errno from windows error
        sock_get_error();
#endif
        int bind_errno = errno;
        qore_socket_close_private_from_controller(priv);
        errno = bind_errno;
        return -1;
    }

    // set port number
    int prt = q_get_port_from_addr(addr);
    priv->port = prt ? prt : -1;
    //printd(5, "QoreSocket::bind(interface, port) returning 0 (success)\n");
    return 0;
}

static int qore_socket_listen_direct(QoreSocket* s, int backlog, ExceptionSink* xsink) {
    return qore_socket_private::get(*s)->listen(backlog, xsink);
}

static int qore_socket_shutdown_direct(QoreSocket* s) {
    return qore_socket_private::get(*s)->shutdown_direct();
}

static int qore_socket_set_no_delay_direct(QoreSocket* s, int nodelay) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    return setsockopt(priv->sock, IPPROTO_TCP, TCP_NODELAY, (SETSOCKOPT_ARG_4)&nodelay, sizeof(int));
}

static int qore_socket_get_no_delay_direct(QoreSocket* s) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    int rc;
    socklen_t optlen = sizeof(int);
    int sorc = getsockopt(priv->sock, IPPROTO_TCP, TCP_NODELAY, (GETSOCKOPT_ARG_4)&rc, &optlen);
    //printd(5, "Socket::getNoDelay() sorc: %d rc: %d optlen: %d\n", sorc, rc, optlen);
    if (sorc) {
        return sorc;
    }
    return rc;
}

static int qore_socket_set_user_timeout_direct(QoreSocket* s, int ms) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    if (ms < 0) {
        ms = 0;
    }
    priv->tcp_user_timeout_ms = ms;
#ifdef TCP_USER_TIMEOUT
    if (priv->sock != QORE_INVALID_SOCKET
            && (priv->sfamily == AF_INET || priv->sfamily == AF_INET6)
            && priv->stype == SOCK_STREAM) {
        unsigned int v = (unsigned int)ms;
        return setsockopt(priv->sock, IPPROTO_TCP, TCP_USER_TIMEOUT,
            (SETSOCKOPT_ARG_4)&v, sizeof(v));
    }
#endif
    return 0;
}

static int qore_socket_get_user_timeout_direct(QoreSocket* s) {
    qore_socket_private* priv = qore_socket_private::get(*s);
#ifdef TCP_USER_TIMEOUT
    if (priv->sock != QORE_INVALID_SOCKET
            && (priv->sfamily == AF_INET || priv->sfamily == AF_INET6)
            && priv->stype == SOCK_STREAM) {
        unsigned int v = 0;
        socklen_t optlen = sizeof(v);
        int sorc = getsockopt(priv->sock, IPPROTO_TCP, TCP_USER_TIMEOUT,
            (GETSOCKOPT_ARG_4)&v, &optlen);
        if (sorc == 0) {
            return (int)v;
        }
        // getsockopt failed (e.g., kernel rejected) — fall back to cached
    }
#endif
    return priv->tcp_user_timeout_ms;
}

static int qore_socket_set_socket_timeout_direct(QoreSocket* s, int optname, int ms) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    struct timeval tv;
    tv.tv_sec  = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;

    return setsockopt(priv->sock, SOL_SOCKET, optname, (SETSOCKOPT_ARG_4)&tv, sizeof(struct timeval));
}

static int qore_socket_get_socket_timeout_direct(QoreSocket* s, int optname) {
    qore_socket_private* priv = qore_socket_private::get(*s);
    return optname == SO_SNDTIMEO ? priv->getSendTimeout() : priv->getRecvTimeout();
}

static int qore_socket_get_port_direct(QoreSocket* s) {
    return qore_socket_private::get(*s)->getPort();
}

/* currently hardcoded to SOCK_STREAM (tcp-only)
   if there is no port specifier, opens UNIX domain socket (if necessary)
   and binds to a local UNIX socket file
   for UNIX domain sockets: AF_UNIX
   - bind("filename");
   for ipv4 (unless an ipv6 address is detected in the host part): AF_INET
   - bind("interface:port");
   for ipv6 sockets: AF_INET6
   - bind("[interface]:port");
*/
int QoreSocket::bind(const char* name, bool reuseaddr) {
    return qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this, name, reuseaddr), "bind");
}

int QoreSocket::bindUNIX(const char* name, int socktype, int protocol, ExceptionSink* xsink) {
    return qore_socket_exec_setup(this,
        new QoreSocketControllerSetupPollOperation(this, name, socktype, protocol), "bindUNIX", xsink);
}

int QoreSocket::bindINET(const char* name, const char* service, bool reuseaddr, int family, int socktype,
        int protocol, ExceptionSink* xsink) {
    return qore_socket_exec_setup(this,
        new QoreSocketControllerSetupPollOperation(this, name, service, reuseaddr, family, socktype, protocol),
        "bindINET", xsink);
}

// currently hardcoded to SOCK_STREAM (tcp-only)
// opens INET socket and binds to a tcp port on all interfaces
// closes socket if already open, because the socket will be
// bound to all interfaces
// * bind(port);
int QoreSocket::bind(int prt, bool reuseaddr) {
    return qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this, prt, reuseaddr), "bind");
}

// to bind to an INET tcp port on a specific interface
int QoreSocket::bind(const char* iface, int prt, bool reuseaddr) {
    return qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this, iface, prt, reuseaddr), "bind");
}

// to bind an INET socket to a particular address
int QoreSocket::bind(const struct sockaddr *addr, int size) {
    ExceptionSink xsink;
    int rc = qore_socket_exec_setup(this,
        new QoreSocketControllerSetupPollOperation(this, addr, size, &xsink), "bind", &xsink);
    // ignore exception; we just use a return code
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocket::bind(int family, const struct sockaddr *addr, int size, int sock_type, int protocol) {
    ExceptionSink xsink;
    int rc = qore_socket_exec_setup(this,
        new QoreSocketControllerSetupPollOperation(this, family, addr, size, sock_type, protocol, &xsink),
        "bind", &xsink);
    // ignore exception; we just use a return code
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

// find out what port we're connected to
int QoreSocket::getPort() {
    return qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this,
            QoreSocketControllerSetupPollOperation::ConfigAction::GetPort),
        "getPort");
}

// QoreSocket::accept()
// returns a new socket
QoreSocket* QoreSocket::accept(SocketSource* source, ExceptionSink* xsink) {
    return qore_socket_exec_accept_socket(this, source, -1, xsink);
}

// QoreSocket::acceptSSL()
// accepts a new connection, negotiates an SSL connection, and returns the new socket
QoreSocket* QoreSocket::acceptSSL(ExceptionSink* xsink, SocketSource* source, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey) {
    return qore_socket_exec_accept_ssl_socket(this, source, -1, cert, pkey, xsink);
}

// accept a connection and replace the socket with the new connection
int QoreSocket::acceptAndReplace(SocketSource* source) {
    QORE_TRACE("QoreSocket::acceptAndReplace()");
    ExceptionSink xsink;
    int rc = qore_socket_exec_accept_replace(this, source, -1, &xsink);
    // ignore exception; we just use a return code
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

QoreSocket* QoreSocket::accept(int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_exec_accept_socket(this, nullptr, timeout_ms, xsink);
}

QoreSocket* QoreSocket::acceptSSL(ExceptionSink* xsink, int timeout_ms, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* pkey) {
    return qore_socket_exec_accept_ssl_socket(this, nullptr, timeout_ms, cert, pkey, xsink);
}

int QoreSocket::acceptAndReplace(int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_exec_accept_replace(this, nullptr, timeout_ms, xsink);
}

int QoreSocket::listen(int backlog) {
    return qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this, backlog), "listen");
}

int QoreSocket::listen() {
    return listen(20);
}

int QoreSocket::send(const char* buf, size_t size) {
    return qore_socket_exec_send_bytes_no_exception(this, buf, size, -1);
}

int QoreSocket::send(const char* buf, size_t size, ExceptionSink* xsink) {
    return qore_socket_exec_send_bytes(this, buf, size, -1, xsink);
}

int QoreSocket::send(const char* buf, size_t size, int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_exec_send_bytes(this, buf, size, timeout_ms, xsink);
}

// converts to socket encoding if necessary
int QoreSocket::send(const QoreString* msg, ExceptionSink* xsink) {
    TempEncodingHelper tstr(msg, priv->enc, xsink);
    if (!tstr)
        return -1;

    return qore_socket_exec_send_bytes(this, tstr->c_str(), tstr->strlen(), -1, xsink);
}

// converts to socket encoding if necessary
int QoreSocket::send(const QoreString* msg, int timeout_ms, ExceptionSink* xsink) {
    TempEncodingHelper tstr(msg, priv->enc, xsink);
    if (!tstr)
        return -1;

    return qore_socket_exec_send_bytes(this, tstr->c_str(), tstr->strlen(), timeout_ms, xsink);
}

// converts to socket encoding if necessary
int QoreSocket::send(const QoreStringNode& msg, int timeout_ms, ExceptionSink* xsink) {
    QoreStringNodeValueHelper tstr(&msg, priv->enc, xsink);
    if (*xsink)
        return -1;

    return qore_socket_exec_send_bytes(this, tstr->c_str(), tstr->strlen(), timeout_ms, xsink);
}

int QoreSocket::send(const BinaryNode* b) {
    return qore_socket_exec_send_bytes_no_exception(this, b->getPtr(), b->size(), -1);
}

int QoreSocket::send(const BinaryNode* b, ExceptionSink* xsink) {
    return qore_socket_exec_send_bytes(this, b->getPtr(), b->size(), -1, xsink);
}

int QoreSocket::send(const BinaryNode* b, int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_exec_send_bytes(this, b->getPtr(), b->size(), timeout_ms, xsink);
}

int QoreSocket::setSendTimeout(int ms) {
    return qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this,
            QoreSocketControllerSetupPollOperation::ConfigAction::SetSendTimeout, ms),
        "setSendTimeout");
}

int QoreSocket::setRecvTimeout(int ms) {
    return qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this,
            QoreSocketControllerSetupPollOperation::ConfigAction::SetRecvTimeout, ms),
        "setRecvTimeout");
}

int QoreSocket::getSendTimeout() const {
    return qore_socket_exec_setup_no_exception(const_cast<QoreSocket*>(this),
        new QoreSocketControllerSetupPollOperation(const_cast<QoreSocket*>(this),
            QoreSocketControllerSetupPollOperation::ConfigAction::GetSendTimeout),
        "getSendTimeout");
}

int QoreSocket::getRecvTimeout() const {
    return qore_socket_exec_setup_no_exception(const_cast<QoreSocket*>(this),
        new QoreSocketControllerSetupPollOperation(const_cast<QoreSocket*>(this),
            QoreSocketControllerSetupPollOperation::ConfigAction::GetRecvTimeout),
        "getRecvTimeout");
}

void QoreSocket::setMaxChunkedBodySize(int64 size) {
    // the limit is only read by the socket's operations, so setting the value it has changes nothing and needs no
    // round trip to the socket's I/O thread
    if (priv->max_chunked_body_size.load(std::memory_order_relaxed) == size) {
        return;
    }
    qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this,
            QoreSocketControllerSetupPollOperation::ConfigAction::SetMaxChunkedBodySize, size),
        "setMaxChunkedBodySize");
}

int64 QoreSocket::getMaxChunkedBodySize() const {
    return priv->max_chunked_body_size.load(std::memory_order_relaxed);
}

void QoreSocket::setMaxHeaderSize(size_t size) {
    // the limit is only read when a section is read, so it needs no round trip to the socket's I/O thread
    priv->max_header_size.store(size, std::memory_order_relaxed);
}

size_t QoreSocket::getMaxHeaderSize() const {
    return priv->getMaxHeaderSize();
}

void QoreSocket::setMaxLineSize(size_t size) {
    // the limit is only read when a line is read, so it needs no round trip to the socket's I/O thread
    priv->max_line_size.store(size, std::memory_order_relaxed);
}

size_t QoreSocket::getMaxLineSize() const {
    return priv->getMaxLineSize();
}

void QoreSocket::setHttp2MaxRequestBodySize(int64 size) {
    // the limit of the socket's HTTP/2 session, if any, always has the effect of the socket's limit (see
    // qore_socket_private::max_http2_body_size), so setting the value the socket has changes nothing and needs no
    // round trip to the socket's I/O thread
    if (priv->max_http2_body_size.load(std::memory_order_relaxed) == size) {
        return;
    }
    qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this,
            QoreSocketControllerSetupPollOperation::ConfigAction::SetHttp2MaxRequestBodySize, size),
        "setHttp2MaxRequestBodySize");
}

int64 QoreSocket::getHttp2MaxRequestBodySize() const {
    return priv->max_http2_body_size.load(std::memory_order_relaxed);
}

void qore_socket_ops::setEventQueueImpl(QoreSocket* b, ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
    b->priv->setEventQueue(xsink, q, arg, with_data);
}

Queue* qore_socket_ops::getQueueImpl(QoreSocket* b) {
    return b->priv->getEventQueue();
}

void QoreSocket::cleanup(ExceptionSink* xsink) {
    priv->cleanup(xsink, false);
}

void qore_socket_private::closeForTeardown(bool sole_owner) {
    // An operation can be registered before it has a descriptor. Such a pollable holds a reference to the
    // underlying socket. A shared Socket object can also have work registered under its own identity.
    if (!sole_owner || !is_unique() || isOpen() || getH2SessionForClose()) {
        qore_socket_exec_close_private(this);
    }
}

void qore_socket_private::cleanup(ExceptionSink* xsink, bool sole_owner) {
    closeForTeardown(sole_owner);
    if (outer_lock) {
        AutoLocker al(*outer_lock);
        cleanupQueues(xsink);
    } else {
        cleanupQueues(xsink);
    }
}

int64 qore_socket_ops::getObjectIDForEventsImpl(QoreSocket* b) {
    return b->priv->getObjectIDForEvents();
}

QoreHashNode* QoreSocket::getPeerInfo(ExceptionSink* xsink) const {
    return getPeerInfo(xsink, true);
}

QoreHashNode* QoreSocket::getSocketInfo(ExceptionSink* xsink) const {
    return getSocketInfo(xsink, true);
}

QoreHashNode* QoreSocket::getPeerInfo(ExceptionSink* xsink, bool host_lookup) const {
    return qore_socket_exec_address_info(const_cast<QoreSocket*>(this),
        QoreSocketControllerAddressInfoPollOperation::Action::Peer, host_lookup, "getPeerInfo",
        "SOCKET-GETPEERINFO-ERROR", xsink);
}

QoreHashNode* QoreSocket::getSocketInfo(ExceptionSink* xsink, bool host_lookup) const {
    return qore_socket_exec_address_info(const_cast<QoreSocket*>(this),
        QoreSocketControllerAddressInfoPollOperation::Action::Socket, host_lookup, "getSocketInfo",
        "SOCKET-GETSOCKETINFO-ERROR", xsink);
}

void qore_socket_ops::setAcceptImpl(QoreSocket* b, QoreObject *o) {
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> info(qore_socket_exec_address_info(b,
        QoreSocketControllerAddressInfoPollOperation::Action::Peer, true, "setAccept",
        "SOCKET-GETPEERINFO-ERROR", &xsink), &xsink);
    if (!xsink && info) {
        qore_socket_private::setAccept(o, **info);
    }
    if (xsink) {
        xsink.clear();
    }
}

void QoreSocket::clearWarningQueue(ExceptionSink* xsink) {
    priv->clearWarningQueue(xsink);
}

void QoreSocket::setWarningQueue(ExceptionSink* xsink, int64 warning_ms, int64 warning_bs, Queue* wq, QoreValue arg, int64 min_ms) {
    priv->setWarningQueue(xsink, warning_ms, warning_bs, wq, arg, min_ms);
}

QoreHashNode* QoreSocket::getUsageInfo() const {
    return priv->getUsageInfo();
}

void QoreSocket::clearStats() {
    priv->clearStats();
}

bool QoreSocket::pendingHttpChunkedBody() const {
    return priv->pendingHttpChunkedBody();
}

void QoreSocket::setSslVerifyMode(int mode) {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        priv->setSslVerifyMode(mode);
        return;
    }

    qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this,
            QoreSocketControllerSetupPollOperation::ConfigAction::SetSslVerifyMode, mode),
        "setSslVerifyMode");
}

int QoreSocket::getSslVerifyMode() const {
    return qore_socket_exec_setup_no_exception(const_cast<QoreSocket*>(this),
        new QoreSocketControllerSetupPollOperation(const_cast<QoreSocket*>(this),
            QoreSocketControllerSetupPollOperation::ConfigAction::GetSslVerifyMode),
        "getSslVerifyMode");
}

void QoreSocket::acceptAllCertificates(bool accept_all) {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        priv->acceptAllCertificates(accept_all);
        return;
    }

    qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this,
            QoreSocketControllerSetupPollOperation::ConfigAction::SetAcceptAllCertificates, accept_all),
        "acceptAllCertificates");
}

bool QoreSocket::getAcceptAllCertificates() const {
    return qore_socket_exec_setup_no_exception(const_cast<QoreSocket*>(this),
        new QoreSocketControllerSetupPollOperation(const_cast<QoreSocket*>(this),
            QoreSocketControllerSetupPollOperation::ConfigAction::GetAcceptAllCertificates),
        "getAcceptAllCertificates") > 0;
}

bool QoreSocket::captureRemoteCertificates(bool set) {
    return qore_socket_exec_setup_no_exception(this,
        new QoreSocketControllerSetupPollOperation(this,
            QoreSocketControllerSetupPollOperation::ConfigAction::CaptureRemoteCertificates, set),
        "captureRemoteCertificates") > 0;
}

QoreObject* QoreSocket::getRemoteCertificate() const {
    if (qore_on_async_io_thread()) {
        if (priv->remote_cert) {
            priv->remote_cert->ref();
            return priv->remote_cert;
        }
        return nullptr;
    }

    ExceptionSink xsink;
    QoreObject* rv = qore_socket_exec_tls_state_object(const_cast<QoreSocket*>(this),
        QoreSocketControllerTlsStatePollOperation::Action::GetRemoteCertificate, "getRemoteCertificate", &xsink);
    if (xsink) {
        xsink.clear();
        return nullptr;
    }
    return rv;
}

int64 QoreSocket::getConnectionId() const {
    return priv->connection_id;
}

QoreSocketTimeoutHelper::QoreSocketTimeoutHelper(QoreSocket& s, const char* op)
        : priv(new PrivateQoreSocketTimeoutHelper(qore_socket_private::get(s), op)) {
}

QoreSocketTimeoutHelper::~QoreSocketTimeoutHelper() {
    delete priv;
}

QoreSocketThroughputHelper::QoreSocketThroughputHelper(QoreSocket& s, bool snd)
        : priv(new PrivateQoreSocketThroughputHelper(qore_socket_private::get(s), snd)) {
}

QoreSocketThroughputHelper::~QoreSocketThroughputHelper() {
    delete priv;
}

void QoreSocketThroughputHelper::finalize(int64 bytes) {
    priv->finalize(bytes);
}

// --- Out-of-line implementations for public DLLEXPORT methods ---
// These were previously inline in QC_SocketPollOperation.h but are now declared
// in the public header include/qore/SocketPollOperation.h without bodies.

// SocketPollSocketOperationBase constructors/destructor
SocketPollSocketOperationBase::SocketPollSocketOperationBase(QoreObject* self)
    : SocketPollOperationBase(self) {
}

SocketPollSocketOperationBase::SocketPollSocketOperationBase(QoreSocketObject* sock)
    : sock(sock) {
}

SocketPollSocketOperationBase::SocketPollSocketOperationBase(QoreSocketObject* sock, unsigned direction)
    : sock(sock), non_block_direction(direction) {
}

SocketPollSocketOperationBase::~SocketPollSocketOperationBase() {
}

// the socket and the goal of an operation of qore/SocketPollOperation.h, kept with the operation (qore#6839)

//! holds the spin lock of the members of a poll operation; the lock is held only to copy a value
class PollMemberSpinLocker {
public:
    DLLLOCAL PollMemberSpinLocker(std::atomic_flag& lock) : lock(lock) {
        while (lock.test_and_set(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
    }

    //! adopts the lock taken by a successful try
    DLLLOCAL PollMemberSpinLocker(std::atomic_flag& lock, bool) : lock(lock) {
    }

    DLLLOCAL ~PollMemberSpinLocker() {
        lock.clear(std::memory_order_release);
    }

private:
    std::atomic_flag& lock;
};

void SocketPollOperationMembers::releaseRemainingPollMembers() {
    // the values are released when the object of the operation is deleted (releasePollMembers()); values that are
    // left (an operation whose object was not deleted normally) are released here, where no exception can be raised
    ExceptionSink xsink;
    poll_sock.discard(&xsink);
    poll_goal.discard(&xsink);
    xsink.clear();
}

void SocketPollOperationMembers::setPollMember(const char* key, QoreValue val, ExceptionSink* xsink) {
    assert(!strcmp(key, "sock") || !strcmp(key, "goal"));
    QoreValue old;
    {
        PollMemberSpinLocker al(poll_member_lock);
        QoreValue& v = key[0] == 's' ? poll_sock : poll_goal;
        old = v;
        // a value that a scan can have read is given up: marked under the lock (design/dgc.md)
        if (poll_scan_holder && old.getType() == NT_OBJECT) {
            poll_scan_holder->edgesRemoved();
        }
        v = val;
    }
    // released outside the lock: the release can run a destructor
    old.discard(xsink);
}

QoreValue SocketPollOperationMembers::getReferencedPollMember(const char* key) const {
    assert(!strcmp(key, "sock") || !strcmp(key, "goal"));
    PollMemberSpinLocker al(poll_member_lock);
    return (key[0] == 's' ? poll_sock : poll_goal).refSelf();
}

void SocketPollOperationMembers::releasePollMembers(ExceptionSink* xsink) {
    QoreValue s, g;
    {
        PollMemberSpinLocker al(poll_member_lock);
        s = poll_sock;
        g = poll_goal;
        // a value that a scan can have read is given up: marked under the lock (design/dgc.md)
        if (poll_scan_holder && s.getType() == NT_OBJECT) {
            poll_scan_holder->edgesRemoved();
        }
        poll_sock = QoreValue();
        poll_goal = QoreValue();
    }
    s.discard(xsink);
    g.discard(xsink);
}

bool SocketPollOperationMembers::scanPollMembers(RObject& obj, RSetHelper& rsh) {
    // the lock is only tried, as for a Queue (see design/dgc.md, "A container that a scan finds locked")
    if (poll_member_lock.test_and_set(std::memory_order_acquire)) {
        rsh.containerContended(obj);
        return false;
    }
    PollMemberSpinLocker al(poll_member_lock, true);
    return poll_sock.getType() == NT_OBJECT && obj.scanCheck(rsh, poll_sock.getInternalNode());
}

bool qore_socket_poll_op_scan_members(AbstractPrivateData* priv_data, RObject& obj, RSetHelper& rsh) {
    // the reference can be the last one if the object is deleted meanwhile: its release is not made in the scan
    QorePollOpOffThreadRef<SocketPollOperationBase> op(reinterpret_cast<SocketPollOperationBase*>(priv_data));
    if (!*op) {
        return false;
    }
    SocketPollOperationMembers* m = dynamic_cast<SocketPollOperationMembers*>(*op);
    return m && m->scanPollMembers(obj, rsh);
}

//! returns the SocketPollOperationMembers base of the operation, or nullptr if it has none (qore#6839)
/** A dynamic_cast across the hierarchy of the operations walks it and compares type names, which would cost every
    access more than the member storage that the fields save; the offset of the base depends only on the dynamic type
    of the operation, so the result is cached per type for each thread (binary modules, which can define operations,
    are not unloaded before the library is cleaned up, so the type_info objects of the cache stay valid)
*/
static SocketPollOperationMembers* qore_poll_op_cast_members(const SocketPollOperationBase* op) {
    struct CastEntry {
        const std::type_info* type = nullptr;
        //! the offset of the base from the SocketPollOperationBase subobject (which can be negative)
        ptrdiff_t offset = 0;
        //! true if the type has the base
        bool has_base = false;
    };
    static thread_local CastEntry cache[8];
    static thread_local unsigned next = 0;
    const std::type_info* type = &typeid(*op);
    const char* base = reinterpret_cast<const char*>(op);
    for (const CastEntry& e : cache) {
        if (e.type == type) {
            return !e.has_base ? nullptr
                : const_cast<SocketPollOperationMembers*>(
                    reinterpret_cast<const SocketPollOperationMembers*>(base + e.offset));
        }
    }
    const SocketPollOperationMembers* m = dynamic_cast<const SocketPollOperationMembers*>(op);
    CastEntry& e = cache[next++ % (sizeof cache / sizeof *cache)];
    e.type = type;
    e.has_base = m;
    e.offset = m ? reinterpret_cast<const char*>(m) - base : 0;
    return const_cast<SocketPollOperationMembers*>(m);
}

//! returns true if the objects of the class keep their socket and goal with their operation (qore#6839)
/** SocketPollOperation and its subclasses; the other poll operations keep them in the private:internal members of
    SocketPollOperationBase
*/
static bool qore_poll_op_class_keeps_members(const QoreObject* obj) {
    const QoreClass* cls = obj->getClass();
    if (cls == QC_SOCKETPOLLOPERATION) {
        return true;
    }
    // the answer is kept with the class, as the hierarchy of a class does not change
    const qore_class_private* cp = qore_class_private::get(*cls);
    signed char v = cp->socket_poll_op_class.load(std::memory_order_relaxed);
    if (v < 0) {
        v = cls->getClass(CID_SOCKETPOLLOPERATION) ? 1 : 0;
        cp->socket_poll_op_class.store(v, std::memory_order_relaxed);
    }
    return v;
}

#ifdef DEBUG
//! returns true if the operation of the object keeps a socket with it (qore#6839)
static bool qore_poll_op_object_keeps_socket(const QoreObject* obj) {
    if (!qore_poll_op_class_keeps_members(obj)) {
        return false;
    }
    ExceptionSink xsink;
    ReferenceHolder<AbstractPrivateData> pd(obj->tryGetReferencedPrivateData(CID_SOCKETPOLLOPERATIONBASE, &xsink),
        &xsink);
    const SocketPollOperationMembers* m = pd ? qore_poll_op_cast_members(static_cast<SocketPollOperationBase*>(*pd))
        : nullptr;
    bool rv = false;
    if (m) {
        ValueHolder v(m->getReferencedPollMember("sock"), &xsink);
        rv = (bool)*v;
    }
    xsink.clear();
    return rv;
}
#endif

QoreObject* SocketPollOperationBase::getReferencedSocketObject(ExceptionSink* xsink) const {
    assert(self);
    // the operations of a SocketPollOperation object keep the socket with the operation, the others in the
    // private:internal member of SocketPollOperationBase (qore#6839)
    const QoreObject* self_obj = *self;
    // the referenced value of the member: returned as it is when it is an object, the usual case
    QoreValue rv;
    // the class of the object decides first (kept with the class): only the operations of the objects of
    // SocketPollOperation or a subclass of it keep the members with the operation, so an operation that runs in the
    // object of another class (the inner operations of an HTTP client operation, for example) reads the member at
    // once, with no cast and no lock
    const SocketPollOperationMembers* m = qore_poll_op_class_keeps_members(self_obj)
        ? qore_poll_op_cast_members(this) : nullptr;
    if (m) {
        // the operation of the object, whose members these are, or an operation that it runs and that shares its
        // object, whose own members are not set and which therefore reads them through the object
        rv = m->getReferencedPollMember("sock");
        if (!rv) {
            rv = qore_poll_op_get_referenced_member(self_obj, "sock", xsink);
        }
    } else {
        // the object keeps the socket in the private:internal member: its class is not SocketPollOperation or a
        // subclass of it, or this operation has no members of its own (the poll operations that are not of
        // qore/SocketPollOperation.h), and no operation that keeps the socket with it runs other operations that have
        // no members of their own in its object
        assert(!qore_poll_op_object_keeps_socket(self_obj));
        rv = self_obj->getReferencedInternalMemberValue("sock", QC_SOCKETPOLLOPERATIONBASE, xsink);
    }
    if (*xsink) {
        rv.discard(xsink);
        return nullptr;
    }
    // an opaque reference to an object reports the type of an object, but get<QoreObject>() does not read it
    if (!rv.isOpaque() && rv.getType() == NT_OBJECT) {
        // the reference of the read is the reference returned
        return rv.get<QoreObject>();
    }
    // a weak or an opaque reference, for example: the object is read with a reference of its own, which is taken
    // only while the object is referenced (qore#7231)
    ValueHolder holder(rv, xsink);
    ValueHolder v(holder->resolveIndirectRef(), xsink);
    if (v->getType() != NT_OBJECT) {
        xsink->raiseException("POLL-ERROR", "'sock' member is no longer an object; got type '%s' instead",
            v->getFullTypeName());
        return nullptr;
    }
    return v.releaseAs<QoreObject>();
}

//! returns the members of the operation of the object that it keeps with the operation, or nullptr (qore#6839)
static SocketPollOperationMembers* qore_poll_op_members(const QoreObject* op_obj,
        ReferenceHolder<AbstractPrivateData>& pd, ExceptionSink* xsink) {
    // only the objects of SocketPollOperation keep them with the operation: the others need no lookup
    if (!qore_poll_op_class_keeps_members(op_obj)) {
        return nullptr;
    }
    pd = op_obj->tryGetReferencedPrivateData(CID_SOCKETPOLLOPERATIONBASE, xsink);
    return pd ? qore_poll_op_cast_members(static_cast<SocketPollOperationBase*>(*pd)) : nullptr;
}

int qore_poll_op_set_member(QoreObject* op_obj, const char* key, QoreValue val, ExceptionSink* xsink) {
    ReferenceHolder<AbstractPrivateData> pd(xsink);
    SocketPollOperationMembers* m = qore_poll_op_members(op_obj, pd, xsink);
    if (*xsink) {
        // an exception was raised (ex: the object was deleted); the value is consumed
        val.discard(xsink);
        return -1;
    }
    if (m) {
        // a strong reference to the socket is reported to the scan for recursive references of the object, as a
        // member is (design/dgc.md Pattern B; the registration is released in SocketPollOperation::destructor())
        bool scan = key[0] == 's' && val.getType() == NT_OBJECT && !m->poll_scan_holder;
        m->setPollMember(key, val, xsink);
        if (scan) {
            qore_object_private* obj = qore_object_private::get(*op_obj);
            obj->incScanPrivateData();
            m->poll_scan_holder = obj;
        }
        return *xsink ? -1 : 0;
    }
    return op_obj->setInternalMemberValue(key, QC_SOCKETPOLLOPERATIONBASE, val, xsink);
}

QoreValue qore_poll_op_get_referenced_member(const QoreObject* op_obj, const char* key, ExceptionSink* xsink) {
    ReferenceHolder<AbstractPrivateData> pd(xsink);
    SocketPollOperationMembers* m = qore_poll_op_members(op_obj, pd, xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (m) {
        return m->getReferencedPollMember(key);
    }
    return op_obj->getReferencedInternalMemberValue(key, QC_SOCKETPOLLOPERATIONBASE, xsink);
}

int qore_poll_op_release_members(QoreObject* self, SocketPollOperationBase* op, ExceptionSink* xsink) {
    if (SocketPollOperationMembers* m = qore_poll_op_cast_members(op)) {
        // the values are released while the registration is held, so that a value given up is marked on the object
        m->releasePollMembers(xsink);
        if (m->poll_scan_holder) {
            m->poll_scan_holder = nullptr;
            qore_object_private::get(*self)->decScanPrivateData();
        }
    }
    return *xsink ? -1 : 0;
}

// SocketRecvPollOperationBase constructor
SocketRecvPollOperationBase::SocketRecvPollOperationBase(QoreSocketObject* sock, bool to_string)
    : SocketPollSocketOperationBase(sock, NB_RECV), to_string(to_string) {
}

void SocketPollSocketOperationBase::abort(ExceptionSink* xsink) {
    // Serialize against I/O-thread continuePoll(): every continuePoll override
    // takes sock->priv->m and may dereference poll_state under it.  Resetting
    // poll_state without the lock would free a SocketSendPollState (or other
    // PollState) out from under an in-flight continuePoll on the AsyncIo
    // controller's I/O thread, leading to a use-after-free where the freed
    // object's `sock` member reads back as a malloc poison value (e.g. crash
    // at sock->ssl with sock = small integer on macOS arm64).
    AutoLocker al(sock->priv->m);
    abortLocked(xsink);
}

void SocketPollSocketOperationBase::abortLocked(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    // abortNeedsClose() must be evaluated BEFORE poll_state.reset(): every override that
    // distinguishes a recoverable abort from an unrecoverable one does so by asking the poll state how
    // many bytes it already consumed, and they all report "close" when there is no poll state at all.
    // Resetting first therefore turns every abort into a close, which makes an ordinary recoverable
    // timeout -- Socket::recv(count, timeout) with no data available, aborted by the async I/O
    // controller when the deadline expires -- tear down a perfectly healthy socket, so the caller that
    // catches SOCKET-TIMEOUT and retries gets SOCKET-NOT-OPEN instead.
    // SocketReadHttpChunkedBodyPollOperation::abort() open-codes this same ordering rather than
    // delegating here.
    bool needs_close = abortNeedsClose();
    poll_state.reset();
    if (set_non_block) {
        sock->priv->clearNonBlock(non_block_direction);
        if (needs_close) {
            qore_socket_close_from_controller(sock->priv->socket);
        }
        set_non_block = false;
        state = SPS_NONE;
    }
}

bool SocketPollSocketOperationBase::abortNeedsClose() const {
    return true;
}

void qore_socket_poll_op_release_claim_if_ended(SocketPollOperationBase* op, bool error) {
    // the decision and the release are made under the socket's lock, under which the operation's state changes (abort()
    // writes it there, from any thread): the claim is released once, in the same transition as the operation's
    // ownership bit, so that neither abort() nor deref() releases it again, which would clear the claim of a later
    // operation on the socket; an operation that ended with an error is marked so, and is not continued again
    if (SocketPollSocketOperationBase* sock_op = dynamic_cast<SocketPollSocketOperationBase*>(op)) {
        qore_socket_poll_socket_operation_base_ops(sock_op).releaseClaimIfEnded(error);
    } else if (SocketAcceptPollSocketOperationBase* accept_op = dynamic_cast<SocketAcceptPollSocketOperationBase*>(op)) {
        accept_op->releaseClaimIfEnded(error);
    }
}

namespace {
//! ends a step of a socket poll operation when it leaves scope (qore_socket_poll_op_continue())
template <typename T>
class SocketPollStepEnd {
public:
    SocketPollStepEnd(SocketPollOperationBase* poll_op, T& op, ExceptionSink* xsink) : poll_op(poll_op), op(op),
            xsink(xsink), had_error(static_cast<bool>(*xsink)) {
    }

    ~SocketPollStepEnd() {
        if (!finished) {
            end(nullptr);
        }
    }

    QoreHashNode* finish(QoreHashNode* rv) {
        finished = true;
        return end(rv);
    }

private:
    SocketPollOperationBase* poll_op;
    T& op;
    ExceptionSink* xsink;
    bool had_error;
    bool finished = false;

    //! ends the step; an operation ended or aborted while the step ran returns neither a live poll info nor a silent
    //! completion, and an abort that waited for the step is made now (qore#8311)
    QoreHashNode* end(QoreHashNode* rv) {
        bool step_error = !had_error && static_cast<bool>(*xsink);
        int outcome = op.endStep(step_error);
        if (outcome && !step_error && !had_error) {
            if (rv) {
                rv->deref(xsink);
                rv = nullptr;
            }
            SocketAcceptPollSocketOperationBase::raiseEnded(xsink);
        }
        if (outcome & QORE_POLL_STEP_ABORT) {
#ifdef DEBUG
            qore_dbg_poll_step_hold(QoreDbgPollStepHoldPoint::AbortDeferred, poll_op);
#endif
            // the abort that another caller requested while the step ran; its exceptions are the step's
            poll_op->abort(xsink);
            op.finishAbort();
        }
        return rv;
    }
};

//! makes an admitted step of @p op, whose begin and end @p ops makes
template <typename T>
QoreHashNode* qore_socket_poll_op_step(SocketPollOperationBase* op, T& ops, ExceptionSink* xsink, bool* rejected,
        bool* terminal) {
    if (int rc = ops.beginStep(xsink)) {
        if (rejected) {
            *rejected = true;
        }
        // the operation has ended (or is being aborted) and will never be continued, unlike one whose step another
        // caller runs
        if (terminal) {
            *terminal = rc == QORE_POLL_BEGIN_ENDED;
        }
        return nullptr;
    }
    SocketPollStepEnd<T> end(op, ops, xsink);
#ifdef DEBUG
    qore_dbg_poll_step_hold(QoreDbgPollStepHoldPoint::Admitted, op);
#endif
    if (ops.checkEnded(xsink)) {
        return nullptr;
    }
#ifdef DEBUG
    qore_dbg_poll_step_hold(QoreDbgPollStepHoldPoint::Checked, op);
#endif
    return end.finish(op->continuePoll(xsink));
}

//! where a refused step reports, for a step nested in the step of a wrapper (a DelegatingPollOperation, a PollPipeline,
//! also nested in each other): the refusal of the inner operation's step, and whether it is terminal, are those of the
//! wrapper's (qore#8311)
struct QorePollStepRefusalReport {
    //! set to true if the step was refused
    bool* rejected = nullptr;
    //! set to true if the refusal is terminal (the operation ended), to false if another caller runs its step
    bool* terminal = nullptr;
};
thread_local QorePollStepRefusalReport qore_poll_step_refusal_report;

//! restores the outer step's report of a refusal
class QorePollStepRefusalScope {
public:
    QorePollStepRefusalScope(const QorePollStepRefusalReport& report) : prev(qore_poll_step_refusal_report) {
        qore_poll_step_refusal_report = report;
    }

    ~QorePollStepRefusalScope() {
        qore_poll_step_refusal_report = prev;
    }

private:
    QorePollStepRefusalReport prev;
};

//! takes an abort for the shared abort entry, or leaves it to the step that runs; see qore_socket_poll_op_abort()
template <typename T>
void qore_socket_poll_op_abort_intern(SocketPollOperationBase* op, T& ops, ExceptionSink* xsink) {
    // a deferred abort is made by the step's end; a pending or running one is the same abort
    if (ops.requestAbort() != QORE_POLL_ABORT_NOW) {
        return;
    }
    op->abort(xsink);
    ops.finishAbort();
}
}

void qore_socket_poll_step_report_rejected(bool terminal) {
    const QorePollStepRefusalReport& report = qore_poll_step_refusal_report;
    if (report.rejected) {
        *report.rejected = true;
    }
    if (report.terminal) {
        *report.terminal = terminal;
    }
}

QoreHashNode* qore_socket_poll_op_continue(SocketPollOperationBase* op, ExceptionSink* xsink, bool* rejected,
        bool* terminal) {
    // a step nested in a wrapper's step reports a refusal, and whether it is terminal, to the wrapper's caller, unless
    // the wrapper asks for them itself
    QorePollStepRefusalReport report = qore_poll_step_refusal_report;
    if (rejected) {
        *rejected = false;
        report.rejected = rejected;
    }
    if (terminal) {
        *terminal = false;
        report.terminal = terminal;
    }
    QorePollStepRefusalScope scope(report);
    if (SocketPollSocketOperationBase* sock_op = dynamic_cast<SocketPollSocketOperationBase*>(op)) {
        qore_socket_poll_socket_operation_base_ops ops(*sock_op);
        return qore_socket_poll_op_step(op, ops, xsink, report.rejected, report.terminal);
    }
    if (SocketAcceptPollSocketOperationBase* accept_op = dynamic_cast<SocketAcceptPollSocketOperationBase*>(op)) {
        return qore_socket_poll_op_step(op, *accept_op, xsink, report.rejected, report.terminal);
    }
    return op->continuePoll(xsink);
}

void ServerInnerAbortGate::wait(QoreThreadLock& lock, const void* self) {
    // the first abort can be waiting for this thread
    if (qore_on_async_io_thread()) {
        return;
    }
#ifdef DEBUG
    // a test is told here that an abort waits for the aborts of the inner operations that another one took
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::ServerAbortWait, self);
#endif
    AutoLocker al(lock);
    while (running) {
        cond.wait(lock);
    }
}

void qore_socket_poll_op_abort(SocketPollOperationBase* op, ExceptionSink* xsink) {
    if (SocketPollSocketOperationBase* sock_op = dynamic_cast<SocketPollSocketOperationBase*>(op)) {
        qore_socket_poll_socket_operation_base_ops ops(*sock_op);
        qore_socket_poll_op_abort_intern(op, ops, xsink);
    } else if (SocketAcceptPollSocketOperationBase* accept_op
            = dynamic_cast<SocketAcceptPollSocketOperationBase*>(op)) {
        qore_socket_poll_op_abort_intern(op, *accept_op, xsink);
    } else {
        op->abort(xsink);
    }
}

#ifdef DEBUG
namespace {
//! the step holds of the tests (qore_dbg_poll_step_hold())
struct QoreDbgPollStepHolds {
    QoreThreadLock m;
    QoreCondition cond;
    //! per point: the operation armed, whether a thread is held there, whether it is released
    const SocketPollOperationBase* armed[4] = {nullptr, nullptr, nullptr, nullptr};
    bool held[4] = {false, false, false, false};
    bool released[4] = {false, false, false, false};
};

QoreDbgPollStepHolds& qore_dbg_poll_step_holds() {
    // never destroyed: code run at exit can still poll (qore#8450)
    static QoreNeverDestroyed<QoreDbgPollStepHolds> holds;
    return holds.value;
}
}

void qore_dbg_poll_step_hold(QoreDbgPollStepHoldPoint point, const SocketPollOperationBase* op) {
    QoreDbgPollStepHolds& h = qore_dbg_poll_step_holds();
    int i = static_cast<int>(point);
    AutoLocker al(h.m);
    if (!op || h.armed[i] != op) {
        return;
    }
    // one hold per arming
    h.armed[i] = nullptr;
    h.held[i] = true;
    h.cond.broadcast();
    while (!h.released[i]) {
        h.cond.wait(h.m);
    }
    h.held[i] = false;
    h.released[i] = false;
    h.cond.broadcast();
}

void qore_dbg_poll_step_arm(int point, const SocketPollOperationBase* op) {
    QoreDbgPollStepHolds& h = qore_dbg_poll_step_holds();
    AutoLocker al(h.m);
    h.armed[point] = op;
    h.released[point] = false;
}

bool qore_dbg_poll_step_wait_held(int point, int timeout_ms) {
    QoreDbgPollStepHolds& h = qore_dbg_poll_step_holds();
    AutoLocker al(h.m);
    while (!h.held[point]) {
        if (h.cond.wait(h.m, timeout_ms)) {
            return h.held[point];
        }
    }
    return true;
}

void qore_dbg_poll_step_release(int point) {
    QoreDbgPollStepHolds& h = qore_dbg_poll_step_holds();
    AutoLocker al(h.m);
    h.armed[point] = nullptr;
    h.released[point] = true;
    h.cond.broadcast();
}
#endif

void qore_socket_poll_op_end_with_error(SocketPollOperationBase* op) {
    if (SocketPollSocketOperationBase* sock_op = dynamic_cast<SocketPollSocketOperationBase*>(op)) {
        qore_socket_poll_socket_operation_base_ops(sock_op).endWithError();
    } else if (SocketAcceptPollSocketOperationBase* accept_op = dynamic_cast<SocketAcceptPollSocketOperationBase*>(op)) {
        accept_op->endWithError();
    } else if (SocketPollOperationBase* inner = qore_delegating_poll_op_inner_base(op)) {
        // the descriptor of a wrapper's wait is its inner operation's: the inner operation, which its caller can
        // still reference, has ended too (qore#8311)
        qore_socket_poll_op_end_with_error(inner);
    } else if (SocketPollOperationBase* delegate = qore_poll_pipeline_delegate_op(op)) {
        // likewise the caller's operation of a pipeline's delegate step
        qore_socket_poll_op_end_with_error(delegate);
    }
}

int qore_socket_poll_socket_operation_base_ops::beginStepImpl(SocketPollSocketOperationBase* b,
        ExceptionSink* xsink) {
    // a Qore-language operation has no socket of its own
    if (!b->sock) {
        return 0;
    }
    AutoLocker al(b->sock->priv->m);
    if (b->ended_with_error || b->abort_pending) {
        SocketAcceptPollSocketOperationBase::raiseEnded(xsink);
        return QORE_POLL_BEGIN_ENDED;
    }
    if (b->step_active) {
        SocketAcceptPollSocketOperationBase::raiseStepActive(xsink);
        return QORE_POLL_BEGIN_BUSY;
    }
    b->step_active = true;
    return 0;
}

int qore_socket_poll_socket_operation_base_ops::checkEndedImpl(SocketPollSocketOperationBase* b,
        ExceptionSink* xsink) {
    if (!b->sock) {
        return 0;
    }
    AutoLocker al(b->sock->priv->m);
    if (b->ended_with_error || b->abort_pending) {
        SocketAcceptPollSocketOperationBase::raiseEnded(xsink);
        return -1;
    }
    return 0;
}

int qore_socket_poll_socket_operation_base_ops::endStepImpl(SocketPollSocketOperationBase* b, bool error) {
    if (!b->sock) {
        return 0;
    }
    AutoLocker al(b->sock->priv->m);
    b->step_active = false;
    int outcome = 0;
    // an abort that waits for the step releases the claim itself, and decides whether the socket is closed
    if (error) {
        b->ended_with_error = true;
        if (!b->abort_pending) {
            qore_socket_poll_claim::releaseLocked(b);
        }
    } else if (b->ended_with_error) {
        if (!b->abort_pending) {
            qore_socket_poll_claim::releaseLocked(b);
        }
        outcome |= QORE_POLL_STEP_ENDED;
    } else if (!b->abort_pending && b->goalReached()) {
        qore_socket_poll_claim::releaseLocked(b);
    }
    if (b->abort_pending) {
        outcome |= QORE_POLL_STEP_ABORT;
    }
    return outcome;
}

int qore_socket_poll_socket_operation_base_ops::requestAbortImpl(SocketPollSocketOperationBase* b) {
    if (!b->sock) {
        return QORE_POLL_ABORT_NOW;
    }
    AutoLocker al(b->sock->priv->m);
    if (b->abort_pending) {
        return QORE_POLL_ABORT_COALESCED;
    }
    // set while the abort runs too, so that no step begins before it has ended, and no other terminal path disposes
    // of the claim, which the abort owns: it decides whether the socket is closed
    b->abort_pending = true;
    return b->step_active ? QORE_POLL_ABORT_DEFERRED : QORE_POLL_ABORT_NOW;
}

void qore_socket_poll_socket_operation_base_ops::finishAbortImpl(SocketPollSocketOperationBase* b) {
    if (!b->sock) {
        return;
    }
    AutoLocker al(b->sock->priv->m);
    // the claim that the abort did not release (it releases it with its close decision) is released now
    qore_socket_poll_claim::releaseLocked(b);
    b->abort_pending = false;
    // an aborted operation has ended: its state could drive a socket that another operation owns by now
    b->ended_with_error = true;
}

void qore_socket_poll_socket_operation_base_ops::endWithErrorImpl(SocketPollSocketOperationBase* b) {
    if (!b->sock) {
        return;
    }
    AutoLocker al(b->sock->priv->m);
    b->ended_with_error = true;
    // an active step's end releases the claim, and a pending abort disposes of it
    if (!b->step_active && !b->abort_pending) {
        qore_socket_poll_claim::releaseLocked(b);
    }
}

void qore_socket_poll_socket_operation_base_ops::releaseClaimIfEndedImpl(SocketPollSocketOperationBase* b,
        bool error) {
    // a Qore-language operation has no socket of its own
    if (!b->sock) {
        return;
    }
    AutoLocker al(b->sock->priv->m);
    // a step that runs in another thread decides for itself, and a pending abort disposes of the claim
    if (b->step_active || b->abort_pending || (!error && !b->goalReached())) {
        return;
    }
    qore_socket_poll_claim::releaseLocked(b);
    if (error) {
        b->ended_with_error = true;
    }
}

void qore_socket_poll_socket_operation_base_ops::releaseSocketClaimImpl(SocketPollSocketOperationBase* b) {
    qore_socket_poll_claim::release(b);
}

void SocketConnectPollOperation::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        // Release poll_state before releasing the non-block claim and deref'ing the socket:
        // the poll state holds a raw qore_socket_private* and may clear pending TLS state
        // or reference sock->sock during destruction.
        poll_state.reset();
        qore_socket_poll_claim::release(this);
        sock->deref(xsink);
        delete this;
    }
}

bool SocketConnectPollOperation::goalReached() const {
    return state == SPS_CONNECTED;
}

int SocketConnectPollOperation::preVerify(ExceptionSink* xsink) {
    return 0;
}

const char* SocketConnectPollOperation::getStateImpl() const {
    switch (state) {
        case SPS_NONE: return "none";
        case SPS_CONNECTING: return "connecting";
        case SPS_CONNECTING_SSL: return "connecting-ssl";
        case SPS_CONNECTED: return "connected";
        default: assert(false);
    }
    return "";
}

void SocketSendPollOperation::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        if (set_non_block) {
            // Dropping the last reference abandons an unfinished operation just like abort().
            // A later TLS call cannot resume it after this owner's buffer is released.
            AutoLocker al(sock->priv->m);
            if (poll_state && qore_socket_private::get(*sock->priv->socket)->ssl.load(std::memory_order_relaxed)
                    && abortNeedsClose()) {
                abortLocked(xsink);
            } else {
                qore_socket_poll_claim::releaseLocked(this);
            }
        }
        poll_state.reset();
        sock->deref(xsink);
        delete this;
    }
}

bool SocketSendPollOperation::goalReached() const {
    return sent;
}

size_t SocketSendPollOperation::getBytesSent() const {
    if (sent) {
        return size;
    }
    if (!poll_state) {
        // either the operation has not been initialized yet (nothing was written) or it has finished: the bytes
        // written before a failure are kept
        return failed_bytes_sent;
    }
    assert(dynamic_cast<SocketSendPollState*>(poll_state.get()));
    return static_cast<SocketSendPollState*>(poll_state.get())->getBytesSent();
}

int64 qore_socket_poll_events_ops::getDeliveredBytes(const SocketSendPollOperation& op) {
    AutoLocker al(op.sock->priv->m);
    return std::max<int64>(0, static_cast<int64>(op.getBytesSent())
        - qore_socket_private::getUnacknowledgedBytes(qore_socket_private::get(*op.sock->priv->socket)->sock));
}

const char* SocketSendPollOperation::getStateImpl() const {
    return sent ? "sent" : "sending";
}

void SocketRecvPollOperationBase::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        if (set_non_block) {
            // Dropping the last reference abandons an unfinished operation just like abort().
            // A later TLS call cannot resume it after this owner's buffer is released.
            AutoLocker al(sock->priv->m);
            if (poll_state && qore_socket_private::get(*sock->priv->socket)->ssl.load(std::memory_order_relaxed)
                    && abortNeedsClose()) {
                abortLocked(xsink);
            } else {
                qore_socket_poll_claim::releaseLocked(this);
            }
        }
        poll_state.reset();
        sock->deref(xsink);
        delete this;
    }
}

void SocketRecvPollOperationBase::abort(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);
    abortLocked(xsink);
}

void SocketRecvPollOperationBase::abortLocked(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    // Clear receive buffer while serialized against continuePoll(); the I/O
    // thread writes `data` under priv->m, so discard must happen under the
    // same lock to avoid racing the producer.
    data.discard();
    SocketPollSocketOperationBase::abortLocked(xsink);
}

bool SocketRecvPollOperationBase::goalReached() const {
    return received;
}

const char* SocketRecvPollOperationBase::getStateImpl() const {
    return received ? "received" : "receiving";
}

QoreValue SocketRecvPollOperationBase::getOutput() const {
    return data ? data->refSelf() : QoreValue();
}

void SocketUpgradeClientSslPollOperation::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        poll_state.reset();
        qore_socket_poll_claim::release(this);
        sock->deref(xsink);
        delete this;
    }
}

bool SocketUpgradeClientSslPollOperation::goalReached() const {
    return done;
}

const char* SocketUpgradeClientSslPollOperation::getStateImpl() const {
    return "connecting-ssl";
}

static QoreValue qore_socket_get_ssl_upgrade_output(my_socket_priv* priv) {
    bool secure = false;
    bool is_http2 = false;
    std::string negotiated_protocol;

    {
        AutoLocker al(priv->m);
        if (priv->valid && priv->socket) {
            qore_socket_private* sp = qore_socket_private::get(*priv->socket);
            if (qore_socket_private::SslRef ssl = sp->getSsl()) {
                secure = true;
                negotiated_protocol = ssl->getAlpnProtocol();
                is_http2 = (negotiated_protocol == "h2");
            }
        }
    }

    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), &xsink);
    h->setKeyValue("secure", secure, &xsink);
    h->setKeyValue("is_http2", is_http2, &xsink);
    if (!negotiated_protocol.empty()) {
        h->setKeyValue("negotiated_protocol", new QoreStringNode(negotiated_protocol), &xsink);
    } else {
        h->setKeyValue("negotiated_protocol", QoreValue(), &xsink);
    }
    if (xsink) {
        xsink.clear();
        return QoreValue();
    }
    return h.release();
}

QoreValue SocketUpgradeClientSslPollOperation::getOutput() const {
    return qore_socket_get_ssl_upgrade_output(sock->priv);
}

void SocketSendAndReadHeaderPollOperation::abort(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);
    // Clear buffers while serialized against continuePoll(); continuePoll()
    // can otherwise finish sending and discard send_data concurrently.
    send_data.discard();
    header_output = nullptr;
    SocketPollSocketOperationBase::abortLocked(xsink);
}

void SocketReadHttpHeaderPollOperation::abort(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);
    // Clear output under priv->m so we don't race continuePoll(), which
    // writes `out` while holding the lock.
    out = nullptr;
    SocketRecvPollOperationBase::abortLocked(xsink);
}

// --- Factory functions for public API (AsyncCompletionAction.h) ---

#include "qore/intern/AsyncCompletionAction.h"
#include "qore/intern/QC_Channel.h"
#include "qore/intern/QC_Promise.h"
#include "qore/intern/QoreEventNotifier.h"

AbstractAsyncAction* createChannelAction(QoreObject* channel_obj, ExceptionSink* xsink) {
    QoreChannel* ch = static_cast<QoreChannel*>(
        const_cast<QoreObject*>(channel_obj)->getReferencedPrivateData(CID_CHANNEL, xsink));
    if (!ch) {
        if (!*xsink) {
            xsink->raiseException("CHANNEL-ERROR", "invalid Channel object");
        }
        return nullptr;
    }
    ChannelAction* action = new ChannelAction(ch);
    ch->deref(xsink);  // ChannelAction refs internally; release getReferencedPrivateData ref
    return action;
}

AbstractAsyncAction* createEventNotifierAction(QoreObject* notifier_obj, ExceptionSink* xsink) {
    QoreEventNotifier* en = static_cast<QoreEventNotifier*>(
        const_cast<QoreObject*>(notifier_obj)->getReferencedPrivateData(CID_EVENTNOTIFIER, xsink));
    if (!en) {
        if (!*xsink) {
            xsink->raiseException("EVENTNOTIFIER-ERROR", "invalid EventNotifier object");
        }
        return nullptr;
    }
    EventNotifierAction* action = new EventNotifierAction(en);
    en->deref(xsink);  // EventNotifierAction refs internally; release getReferencedPrivateData ref
    return action;
}

AbstractAsyncAction* createPromiseWithNotifierAction(QoreObject* promise_obj,
        QoreObject* notifier_obj, ExceptionSink* xsink) {
    // Extract Promise private data
    QorePromise* promise = static_cast<QorePromise*>(
        const_cast<QoreObject*>(promise_obj)->getReferencedPrivateData(CID_PROMISE, xsink));
    if (!promise) {
        if (!*xsink) {
            xsink->raiseException("PROMISE-ERROR", "invalid Promise object");
        }
        return nullptr;
    }

    // Extract EventNotifier private data
    QoreEventNotifier* en = static_cast<QoreEventNotifier*>(
        const_cast<QoreObject*>(notifier_obj)->getReferencedPrivateData(CID_EVENTNOTIFIER, xsink));
    if (!en) {
        promise->deref(xsink);
        if (!*xsink) {
            xsink->raiseException("EVENTNOTIFIER-ERROR", "invalid EventNotifier object");
        }
        return nullptr;
    }

    // Build CompositeAction: PromiseAction resolves first, then EventNotifierAction wakes poll loop
    CompositeAction* composite = new CompositeAction();
    PromiseAction* pa = new PromiseAction(promise, promise_obj);
    promise->deref(xsink);  // PromiseAction refs internally
    EventNotifierAction* ena = new EventNotifierAction(en);
    en->deref(xsink);       // EventNotifierAction refs internally
    composite->add(pa);
    pa->deref(xsink);       // composite holds ref
    composite->add(ena);
    ena->deref(xsink);      // composite holds ref
    return composite;
}

// --- End of out-of-line implementations ---

SocketConnectPollOperation::SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* target,
        QoreSocketObject* sock) : SocketPollSocketOperationBase(sock), target(target),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    init(xsink, ssl);
}

SocketConnectPollOperation::SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* target,
        QoreSocketObject* sock, bool defer_init) : SocketPollSocketOperationBase(sock), target(target),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    init(xsink, ssl, defer_init);
}

SocketConnectPollOperation::SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* target,
        QoreSocketObject* sock, bool defer_init, QoreSandboxManager* sandbox_manager)
        : SocketPollSocketOperationBase(sock), target(target), sandbox_manager(sandbox_manager) {
    if (sandbox_manager) {
        sandbox_manager->ref();
    }
    init(xsink, ssl, defer_init);
}

SocketConnectPollOperation::SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* host,
        const char* service, int family, int socktype, int protocol, QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock), target(host), service(service), connect_target(ConnectTarget::Inet),
            family(family), socktype(socktype), protocol(protocol),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    init(xsink, ssl);
}

SocketConnectPollOperation::SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* host,
        const char* service, int family, int socktype, int protocol, QoreSocketObject* sock, bool defer_init)
        : SocketPollSocketOperationBase(sock), target(host), service(service), connect_target(ConnectTarget::Inet),
            family(family), socktype(socktype), protocol(protocol),
            sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    init(xsink, ssl, defer_init);
}

SocketConnectPollOperation::SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* path,
        int socktype, int protocol, QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock), target(path), connect_target(ConnectTarget::Unix),
            socktype(socktype), protocol(protocol), sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    init(xsink, ssl);
}

SocketConnectPollOperation::SocketConnectPollOperation(ExceptionSink* xsink, bool ssl, const char* path,
        int socktype, int protocol, QoreSocketObject* sock, bool defer_init)
        : SocketPollSocketOperationBase(sock), target(path), connect_target(ConnectTarget::Unix),
            socktype(socktype), protocol(protocol), sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    init(xsink, ssl, defer_init);
}

void SocketConnectPollOperation::init(ExceptionSink* xsink, bool ssl) {
    init(xsink, ssl, false);
}

void SocketConnectPollOperation::init(ExceptionSink* xsink, bool ssl, bool defer_init) {
    sgoal = ssl ? SPG_CONNECT_SSL : SPG_CONNECT;
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

void SocketConnectPollOperation::initLocked(ExceptionSink* xsink) {
    // socket lock must be held here
    assert(sock->priv->m.trylock());
    if (initialized) {
        return;
    }
    initialized = true;

    // throw an exception and exit if the object is no longer valid
    if (sock->priv->checkValid(xsink)) {
        return;
    }

    if (preVerify(xsink)) {
        return;
    }
    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_ALL, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink);
    if (!rc) {
        set_non_block = true;
        std::string trace_target = getTraceTarget();
        ASYNC_IO_TRACE("SocketConnectPoll: startConnect target='%s' ssl=%d\n",
            trace_target.c_str(), (int)(sgoal == SPG_CONNECT_SSL));
        poll_state.reset(startConnect(xsink));
        if (!*xsink) {
            if (poll_state) {
                ASYNC_IO_TRACE("SocketConnectPoll: connect EINPROGRESS target='%s'\n", trace_target.c_str());
                state = SPS_CONNECTING;
            } else {
                ASYNC_IO_TRACE("SocketConnectPoll: connect IMMEDIATE target='%s'\n", trace_target.c_str());
                if (sgoal == SPG_CONNECT) {
                    qore_socket_poll_claim::releaseLocked(this);
                    connected();
                } else {
                    assert(sgoal == SPG_CONNECT_SSL);
                    startSslConnect(xsink);
                }
            }
        } else {
            ASYNC_IO_TRACE("SocketConnectPoll: startConnect FAILED target='%s'\n", trace_target.c_str());
        }
        if (*xsink) {
            qore_socket_poll_claim::releaseLocked(this);
        }
    }
}

AbstractPollState* SocketConnectPollOperation::startConnect(ExceptionSink* xsink) {
    qore_socket_private* socket_priv = qore_socket_private::get(*sock->priv->socket);

    switch (connect_target) {
        case ConnectTarget::Auto:
            if (const char* p = strrchr(target.c_str(), ':')) {
                QoreString host(target.c_str(), p - target.c_str());
                QoreString service(p + 1);
                if (host.strlen() > 2 && host[0] == '[' && host[host.strlen() - 1] == ']') {
                    host.terminate(host.strlen() - 1);
                    return new SocketConnectInetHappyEyeballsPollState(xsink, socket_priv, host.c_str() + 1,
                        service.c_str(), AF_INET6, SOCK_STREAM, 0, *sandbox_manager);
                }
                return new SocketConnectInetHappyEyeballsPollState(xsink, socket_priv, host.c_str(),
                    service.c_str(), AF_UNSPEC, SOCK_STREAM, 0, *sandbox_manager);
            }
#ifndef _Q_WINDOWS
            return new SocketConnectUnixPollState(xsink, socket_priv, target.c_str(), SOCK_STREAM, 0,
                *sandbox_manager);
#else
            missing_function_error("Socket::startConnect(<UNIX socket file>)", "UNIX_FILEMGT", xsink);
            return nullptr;
#endif
        case ConnectTarget::Inet:
            return new SocketConnectInetHappyEyeballsPollState(xsink, socket_priv, target.c_str(), service.c_str(),
                family, socktype, protocol, *sandbox_manager);
        case ConnectTarget::Unix:
#ifndef _Q_WINDOWS
            return new SocketConnectUnixPollState(xsink, socket_priv, target.c_str(), socktype, protocol,
                *sandbox_manager);
#else
            missing_function_error("Socket::startConnect(<UNIX socket file>)", "UNIX_FILEMGT", xsink);
            return nullptr;
#endif
        default:
            assert(false);
    }
    return nullptr;
}

std::string SocketConnectPollOperation::getTraceTarget() const {
    if (connect_target == ConnectTarget::Inet) {
        std::string rv = target;
        rv += ':';
        rv += service;
        return rv;
    }
    return target;
}

QoreHashNode* SocketConnectPollOperation::continuePoll(ExceptionSink* xsink) {
    QoreHashNode* rv = nullptr;

    AutoLocker al(sock->priv->m);

    if (!initialized) {
        initLocked(xsink);
        if (*xsink || state == SPS_CONNECTED || state == SPS_NONE) {
            return nullptr;
        }
    }

    if (state == SPS_CONNECTED) {
        // throw an exception and exit if the object is no longer valid
        if (sock->priv->checkValid(xsink)) {
            return nullptr;
        }
    } else {
        auto* he_state = state == SPS_CONNECTING
            ? dynamic_cast<SocketConnectInetHappyEyeballsPollState*>(poll_state.get())
            : nullptr;
        bool resolving = he_state && he_state->getState() == HEBS_RESOLVING;
        // During async DNS resolution there is not yet a primary socket fd.
        // Once resolution finishes, connect opens the first nonblocking fd and
        // the normal open check applies again.
        int rc = resolving ? sock->priv->checkValid(xsink) : sock->priv->checkOpen(xsink);
        if (rc) {
            return nullptr;
        }
    }

    switch (state) {
        case SPS_CONNECTING: {
            int rc = checkContinuePoll(xsink);
            if (rc != 0) {
                if (*xsink) {
                    break;
                }
                // Happy Eyeballs can be waiting on c-ares resolver fds before a
                // primary socket exists, or on extra racing connect fds.
                // Note: deliberately not restricted to dual-family races; RFC 8305 staggers
                // attempts between every address, so a single-family multi-address host needs the
                // extra fds and the stagger timer surfaced here as well, otherwise a non-responding
                // first address stalls the connect for the entire operation budget
                auto* he_state = dynamic_cast<SocketConnectInetHappyEyeballsPollState*>(poll_state.get());
                if (he_state && (he_state->getState() == HEBS_RESOLVING
                        || he_state->getState() == HEBS_RACING)) {
                    std::vector<std::pair<int, int>> extra_fds;
                    he_state->getExtraFds(extra_fds);
                    if (he_state->takeFdSetChanged()) {
                        bumpFdGeneration();
                    }
                    rv = getSocketPollInfoHash(xsink, he_state->getPrimaryPollEvents(rc), extra_fds);
                    if (rv) {
                        int poll_timeout_ms = he_state->getPollTimeoutMs();
                        if (poll_timeout_ms >= 0) {
                            rv->setKeyValue("poll_timeout_ms", poll_timeout_ms, xsink);
                        }
                    }
                } else {
                    rv = getSocketPollInfoHash(xsink, rc);
                }
                break;
            }

            // if we are just connecting, we are done
            if (sgoal == SPG_CONNECT) {
                // SPS_CONNECTED set below
                break;
            }

            assert(sgoal == SPG_CONNECT_SSL);

            if (startSslConnect(xsink)) {
                break;
            }
        }
        // fall down to next case

        case SPS_CONNECTING_SSL: {
            int rc = checkContinuePoll(xsink);
            if (rc != 0) {
                rv = *xsink ? nullptr : getSocketPollInfoHash(xsink, rc);
                break;
            }

            // SPS_CONNECTED set below
            break;
        }

        case SPS_CONNECTED: {
            break;
        }

        case SPS_NONE: {
            // aborted
            break;
        }

        default:
            assert(false);
    }

    if (!rv) {
        if (*xsink) {
            state = SPS_NONE;
        } else {
            connected();
        }
        // the flag and the ownership bit in one transition under the lock: a completed connect that is continued again,
        // or released later, leaves the claim of a later operation on the socket alone (qore#8298)
        qore_socket_poll_claim::releaseLocked(this);
    } else {
        assert(!*xsink);
    }
    return rv;
}

void SocketConnectPollOperation::connected() {
    // socket lock must be held here
    assert(sock->priv->m.trylock());
    state = SPS_CONNECTED;
}

int SocketConnectPollOperation::startSslConnect(ExceptionSink* xsink) {
    // socket lock must be held here
    assert(sock->priv->m.trylock());

    state = SPS_CONNECTING_SSL;

    poll_state.reset(sock->priv->socket->startSslConnect(xsink, sock->priv->cert, sock->priv->pk));
    if (*xsink) {
        poll_state.reset();
        state = SPS_NONE;
        return -1;
    }
    return 0;
}

int SocketConnectPollOperation::checkContinuePoll(ExceptionSink* xsink) {
    // socket lock must be held here
    assert(sock->priv->m.trylock());
    assert(poll_state.get());

    // see if we are able to continue
    int rc = poll_state->continuePoll(xsink);
    //printd(5, "SocketConnectPollOperation::continuePoll() state: %s rc: %d (exp: %d)\n", getStateImpl(), rc,
    //    (int)*xsink);
    if (*xsink) {
        assert(rc < 0);
        state = SPS_NONE;
        return -1;
    }
    if (!rc) {
        // release the AbstractPollState value
        poll_state.reset();
    }
    return rc;
}

SocketAcceptPollOperation::SocketAcceptPollOperation(ExceptionSink* xsink, QoreSocketObject* sock)
        : SocketAcceptPollOperation(xsink, sock, sock->priv->cert && sock->priv->pk) {
}

SocketAcceptPollOperation::SocketAcceptPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool ssl)
        : SocketAcceptPollOperation(xsink, sock, ssl, nullptr, false) {
}

SocketAcceptPollOperation::SocketAcceptPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool ssl,
        bool defer_init) : SocketAcceptPollOperation(xsink, sock, ssl, nullptr, defer_init) {
}

SocketAcceptPollOperation::SocketAcceptPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool ssl,
        SocketSource* source) : SocketAcceptPollOperation(xsink, sock, ssl, source, false) {
}

SocketAcceptPollOperation::SocketAcceptPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool ssl,
        SocketSource* source, bool defer_init) : SocketAcceptPollSocketOperationBase(sock),
        // Store a null ExceptionSink* in this long-lived holder rather than the
        // constructor's transient stack sink: deref()/abort() deref the cached
        // object with a valid current sink, and this null guards the
        // ~ReferenceHolder fallback against using a dangling sink (matches the
        // FtpControlPollOperation client_sock_obj convention).
        accepted_socket_obj(nullptr),
        source(source) {
    sgoal = ssl ? SPG_ACCEPT_SSL : SPG_ACCEPT;
    init(xsink, defer_init);
}

void SocketAcceptPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    if (defer_init) {
        controller_deferred_init = true;
        controller_deferred_tid = q_gettid();
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

void SocketAcceptPollOperation::initLocked(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return;
    }
    // throw an exception and exit if the object is no longer valid
    if (sock->priv->checkValid(xsink)) {
        return;
    }

    if (preVerify(xsink)) {
        return;
    }
    int rc = controller_deferred_init
        ? sock->priv->setNonBlockAcceptFromAsyncController(xsink, controller_deferred_tid)
        : sock->priv->setNonBlockAccept(xsink);
    if (!rc) {
        set_non_block_accept = true;
        poll_state.reset(new SocketAcceptPollState(xsink, sock->priv->socket->priv, source));
        if (!*xsink) {
            assert(poll_state);
            state = SPS_ACCEPTING;
        }
        if (*xsink) {
            releaseAcceptClaimLocked();
        }
    }
    if (!*xsink && poll_state) {
        initialized = true;
    }
}

QoreHashNode* SocketAcceptPollOperation::continuePoll(ExceptionSink* xsink) {
    QoreHashNode* rv = nullptr;

    AutoLocker al(sock->priv->m);

    if (!initialized) {
        initLocked(xsink);
        if (*xsink || !initialized) {
            return nullptr;
        }
    }

    if (state == SPS_ACCEPTED) {
        // throw an exception and exit if the object is no longer valid; the claim on the listening socket is released
        // once at this terminal exit (qore#8298)
        if (sock->priv->checkValid(xsink)) {
            releaseAcceptClaimLocked();
            return nullptr;
        }
    } else {
        // throw an exception and exit if the object is no longer open or valid
        if (sock->priv->checkOpen(xsink)) {
            releaseAcceptClaimLocked();
            return nullptr;
        }
    }

    switch (state) {
        case SPS_ACCEPTING: {
            int rc = checkContinuePoll(xsink);
            if (rc != 0) {
                rv = *xsink ? nullptr : getSocketPollInfoHash(xsink, rc);
                break;
            }

            // if we are just accepting, we are done
            if (sgoal == SPG_ACCEPT) {
                // SPS_ACCEPTED set below
                break;
            }

            assert(sgoal == SPG_ACCEPT_SSL);

            if (startSslAccept(xsink)) {
                break;
            }
        }
        // fall down to next case

        case SPS_ACCEPTING_SSL: {
            int rc = checkContinuePoll(xsink);
            if (rc != 0) {
                rv = *xsink ? nullptr : getSocketPollInfoHash(xsink, rc);
                break;
            }

            // SPS_ACCEPTED set below
            break;
        }

        case SPS_ACCEPTED: {
            break;
        }

        case SPS_NONE: {
            // aborted
            break;
        }

        default:
            assert(false);
    }

    if (!rv) {
        if (*xsink) {
            state = SPS_NONE;
        } else {
            accepted();
        }
        // once: an accept that has ended (and is continued again) has released its claim already (qore#8298)
        releaseAcceptClaimLocked();
    } else {
        assert(!*xsink);
    }
    return rv;
}

void SocketAcceptPollOperation::accepted() {
    // socket lock must be held here
    assert(sock->priv->m.trylock());
    state = SPS_ACCEPTED;
}

int SocketAcceptPollOperation::startSslAccept(ExceptionSink* xsink) {
    // socket lock must be held here
    assert(sock->priv->m.trylock());

    state = SPS_ACCEPTING_SSL;
    // The poll socket switches from the listening socket to the accepted client socket for the TLS handshake.  The
    // controller caches registrations by event mask, so force a full registration update even if both phases wait
    // for the same events.
    bumpFdGeneration();

    assert(accepted_socket);
    // we have the original socket locked, but do the SSL accept operation on the new socket without any locks,
    // however, since no one else can access it yet, this is safe
    poll_state.reset(accepted_socket->priv->socket->startSslAccept(xsink, accepted_socket->priv->cert,
            accepted_socket->priv->pk));
    if (*xsink) {
        poll_state.reset();
        state = SPS_NONE;
        return -1;
    }
    return 0;
}

int SocketAcceptPollOperation::checkContinuePoll(ExceptionSink* xsink) {
    // socket lock must be held here
    assert(sock->priv->m.trylock());
    assert(poll_state.get());

    // see if we are able to continue
    int rc = poll_state->continuePoll(xsink);
    //printd(5, "SocketAcceptPollOperation::continuePoll() state: %s rc: %d (exp: %d)\n", getStateImpl(), rc,
    //    (int)*xsink);
    if (*xsink) {
        assert(rc < 0);
        state = SPS_NONE;
        return -1;
    }
    if (!rc) {
        if (state == SPS_ACCEPTING) {
            // save socket info for getOutput() value
            assert(dynamic_cast<SocketAcceptPollState*>(poll_state.get()));
            int descriptor = reinterpret_cast<SocketAcceptPollState*>(poll_state.get())->getDescriptor();
            accepted_socket = new QoreSocketObject(*sock, descriptor);
            // accepted with qore_accept_nonblock(); the constructor, which other code can give any descriptor, does
            // not assume it
            qore_socket_private::get(*accepted_socket->priv->socket)->fd_nonblocking.store(true,
                std::memory_order_relaxed);
        }
        // release the AbstractPollState value
        poll_state.reset();
    }
    return rc;
}

QoreValue SocketAcceptPollOperation::getOutput() const {
    AutoLocker al(sock->priv->m);
    // If we have a cached QoreObject wrapper (from SSL handshake polling), return that
    if (accepted_socket_obj) {
        // Release the cached object and clear accepted_socket to avoid double-free
        accepted_socket.discard();
        return accepted_socket_obj.release();
    }
    if (accepted_socket) {
        return new QoreObject(QC_SOCKET, getProgram(), accepted_socket.release());
    }
    return QoreValue();
}

SocketUpgradeClientSslPollOperation::SocketUpgradeClientSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock) {
    init(xsink, false);
}

SocketUpgradeClientSslPollOperation::SocketUpgradeClientSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        bool defer_init) : SocketPollSocketOperationBase(sock) {
    init(xsink, defer_init);
}

SocketUpgradeClientSslPollOperation::SocketUpgradeClientSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        bool defer_init, SslUpgradeMode mode) : SocketPollSocketOperationBase(sock), mode(mode) {
    init(xsink, defer_init);
}

void SocketUpgradeClientSslPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

// Both raw sockets and HTTP operations use the same TLS state machine. An HTTP credential is passed directly
// to that handshake so the Socket returned to the caller cannot use it for another connection.
static AbstractPollState* qore_start_client_tls_locked(my_socket_priv& priv, ExceptionSink* xsink,
        SslUpgradeMode mode, QoreSSLCertificate* certificate, QoreSSLPrivateKey* private_key) {
    assert(priv.m.trylock());
    switch (mode) {
        case SslUpgradeMode::Normal:
            return priv.socket->startSslConnect(xsink, certificate, private_key);
        case SslUpgradeMode::Proxy:
            return qore_socket_ops(priv.socket).startProxySslConnect(xsink);
        case SslUpgradeMode::Layered:
            return qore_socket_ops(priv.socket).startLayeredSslConnect(xsink, certificate, private_key);
    }
    assert(false);
    return nullptr;
}

class HttpClientSslUpgradePollOperation final : public SocketUpgradeClientSslPollOperation {
public:
    HttpClientSslUpgradePollOperation(ExceptionSink* xsink, QoreSocketObject* socket, SslUpgradeMode mode,
            QoreSSLCertificate* certificate, QoreSSLPrivateKey* private_key, int64 credential_connection_id)
            : SocketUpgradeClientSslPollOperation(xsink, socket, true, mode) {
        my_socket_priv& priv = *my_socket_priv::getPriv(*socket);
        AutoLocker al(priv.m);
        if (credential_connection_id != priv.socket->getConnectionId()) {
            xsink->raiseException("HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR", "the connection selected for TLS was replaced");
            return;
        }
        if (priv.checkOpen(xsink) || priv.setNonBlock(xsink)) {
            return;
        }
        set_non_block = true;
        try {
            poll_state.reset(qore_start_client_tls_locked(priv, xsink, mode,
                certificate ? certificate : priv.cert, private_key ? private_key : priv.pk));
        } catch (...) {
            set_non_block = false;
            priv.clearNonBlock();
            throw;
        }
    }
};

SocketUpgradeClientSslPollOperation* qore_http_client_ssl_upgrade(ExceptionSink* xsink,
        QoreSocketObject* sock, SslUpgradeMode mode, QoreSSLCertificate* certificate, QoreSSLPrivateKey* private_key,
        int64 credential_connection_id) {
    if (credential_connection_id < 0) {
        return new SocketUpgradeClientSslPollOperation(xsink, sock, false, mode);
    }
    return new HttpClientSslUpgradePollOperation(xsink, sock, mode, certificate, private_key, credential_connection_id);
}

void SocketUpgradeClientSslPollOperation::initLocked(ExceptionSink* xsink) {
    // socket lock must be held here
    assert(sock->priv->m.trylock());
    if (initialized) {
        return;
    }
    initialized = true;

    // Throw an exception and exit if the object is no longer open and valid. If SSL is already active, then the
    // upgrade is already complete.
    if (sock->priv->checkOpen(xsink)) {
        return;
    }
    // a layered connection is made on a socket that already has a TLS connection
    if (mode != SslUpgradeMode::Layered && qore_socket_private::get(*sock->priv->socket)->hasSsl()) {
        done = true;
        return;
    }

    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_ALL, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink);
    if (!rc) {
        set_non_block = true;

        try {
            poll_state.reset(qore_start_client_tls_locked(*sock->priv, xsink, mode, sock->priv->cert, sock->priv->pk));
        } catch (...) {
            set_non_block = false;
            sock->priv->clearNonBlock();
            throw;
        }
        if (*xsink) {
            qore_socket_poll_claim::releaseLocked(this);
        }
    }
}

QoreHashNode* SocketUpgradeClientSslPollOperation::continuePoll(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);

    if (done) {
        return nullptr;
    }

    if (!initialized) {
        if (poll_state) {
            // The HTTP handshake was initialized with its operation-owned credentials under the socket lock.
            initialized = true;
        } else {
            initLocked(xsink);
            if (*xsink || done) {
                return nullptr;
            }
        }
    }

    // throw an exception and exit if the object is no longer open and valid
    if (sock->priv->checkOpen(xsink)) {
        return nullptr;
    }

    assert(poll_state);

    // see if we are able to continue
    int rc = poll_state->continuePoll(xsink);
    //printd(5, "SocketUpgradeClientSslPollOperation::continuePoll() state: %s rc: %d (exp: %d)\n", getStateImpl(),
    //    rc, (int)*xsink);
    if (*xsink) {
        assert(rc < 0);
        return nullptr;
    }
    if (!rc) {
        // release the AbstractPollState value
        poll_state.reset();
        qore_socket_poll_claim::releaseLocked(this);
        done = true;
        return nullptr;
    }

    return getSocketPollInfoHash(xsink, rc);
}

SocketUpgradeServerSslPollOperation::SocketUpgradeServerSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock) {
    init(xsink, false);
}

SocketUpgradeServerSslPollOperation::SocketUpgradeServerSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        bool defer_init) : SocketPollSocketOperationBase(sock) {
    init(xsink, defer_init);
}

void SocketUpgradeServerSslPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

void SocketUpgradeServerSslPollOperation::initLocked(ExceptionSink* xsink) {
    // socket lock must be held here
    assert(sock->priv->m.trylock());
    if (initialized) {
        return;
    }
    initialized = true;

    // Throw an exception and exit if the object is no longer open and valid. If SSL is already active, then the
    // upgrade is already complete.
    if (sock->priv->checkOpen(xsink)) {
        return;
    }
    if (qore_socket_private::get(*sock->priv->socket)->hasSsl()) {
        done = true;
        return;
    }

    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_ALL, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink);
    if (!rc) {
        set_non_block = true;

        try {
            poll_state.reset(sock->priv->socket->startSslAccept(xsink, sock->priv->cert, sock->priv->pk));
        } catch (...) {
            set_non_block = false;
            sock->priv->clearNonBlock();
            throw;
        }
        if (*xsink) {
            poll_state.reset();
            qore_socket_poll_claim::releaseLocked(this);
        }
    }
}

QoreHashNode* SocketUpgradeServerSslPollOperation::continuePoll(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);

    if (done) {
        return nullptr;
    }

    if (!initialized) {
        initLocked(xsink);
        if (*xsink || done) {
            return nullptr;
        }
    }

    // throw an exception and exit if the object is no longer open and valid
    if (sock->priv->checkOpen(xsink)) {
        return nullptr;
    }

    assert(poll_state);

    // see if we are able to continue
    int rc = poll_state->continuePoll(xsink);
    //printd(5, "SocketUpgradeServerSslPollOperation::continuePoll() state: %s rc: %d (exp: %d)\n", getStateImpl(),
    //    rc, (int)*xsink);
    if (*xsink) {
        assert(rc < 0);
        return nullptr;
    }
    if (!rc) {
        // release the AbstractPollState value
        poll_state.reset();
        qore_socket_poll_claim::releaseLocked(this);
        done = true;
        return nullptr;
    }

    return getSocketPollInfoHash(xsink, rc);
}

QoreValue SocketUpgradeServerSslPollOperation::getOutput() const {
    return qore_socket_get_ssl_upgrade_output(sock->priv);
}

SocketShutdownSslPollOperation::SocketShutdownSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock) {
    init(xsink, false);
}

SocketShutdownSslPollOperation::SocketShutdownSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        bool defer_init) : SocketPollSocketOperationBase(sock) {
    init(xsink, defer_init);
}

void SocketShutdownSslPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

void SocketShutdownSslPollOperation::initLocked(ExceptionSink* xsink) {
    // socket lock must be held here
    assert(sock->priv->m.trylock());
    if (initialized) {
        return;
    }
    initialized = true;

    if (sock->priv->checkValid(xsink)) {
        return;
    }
    if (!sock->priv->socket->isOpen() || !qore_socket_private::get(*sock->priv->socket)->hasSsl()) {
        done = true;
        return;
    }

    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_ALL, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink);
    if (!rc) {
        set_non_block = true;
        poll_state.reset(new SocketShutdownSslPollState(xsink, qore_socket_private::get(*sock->priv->socket)));
        if (*xsink) {
            poll_state.reset();
            qore_socket_poll_claim::releaseLocked(this);
        }
    }
}

QoreHashNode* SocketShutdownSslPollOperation::continuePoll(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);

    if (done) {
        return nullptr;
    }

    if (!initialized) {
        initLocked(xsink);
        if (*xsink || done) {
            return nullptr;
        }
    }

    if (sock->priv->checkValid(xsink)) {
        return nullptr;
    }
    if (!sock->priv->socket->isOpen() || !qore_socket_private::get(*sock->priv->socket)->hasSsl()) {
        qore_socket_poll_claim::releaseLocked(this);
        done = true;
        return nullptr;
    }

    assert(poll_state);
    int rc = poll_state->continuePoll(xsink);
    if (*xsink) {
        assert(rc < 0);
        return nullptr;
    }
    if (!rc) {
        poll_state.reset();
        qore_socket_poll_claim::releaseLocked(this);
        done = true;
        return nullptr;
    }

    return getSocketPollInfoHash(xsink, rc);
}

SocketLingeringClosePollOperation::SocketLingeringClosePollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        int64 max_discard) : SocketPollSocketOperationBase(sock), max_discard(max_discard > 0 ? max_discard : 0) {
    AutoLocker al(sock->priv->m);
    if (sock->priv->checkValid(xsink) || !sock->priv->socket->isOpen()) {
        phase = Phase::Closed;
        return;
    }
    if (sock->priv->setNonBlock(xsink)) {
        // the operation cannot be driven; the connection is closed without waiting
        qore_socket_close_from_controller(sock->priv->socket);
        phase = Phase::Closed;
        return;
    }
    set_non_block = true;
    qore_socket_private* qsp = qore_socket_private::get(*sock->priv->socket);
    if (qsp->ssl) {
        poll_state.reset(new SocketShutdownSslPollState(xsink, qsp));
    } else {
        startDrain();
    }
}

QoreHashNode* SocketLingeringClosePollOperation::continuePoll(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);

    if (phase == Phase::Closed) {
        return nullptr;
    }
    if (!sock->priv->socket->isOpen()) {
        // closed by another thread
        qore_socket_poll_claim::releaseLocked(this);
        poll_state.reset();
        phase = Phase::Closed;
        return nullptr;
    }

    if (phase == Phase::TlsShutdown) {
        assert(poll_state);
        int rc = poll_state->continuePoll(xsink);
        if (rc > 0) {
            return getSocketPollInfoHash(xsink, rc);
        }
        poll_state.reset();
        if (rc < 0) {
            // the alert cannot be sent, because the connection is broken: there is nothing left to wait for
            xsink->clear();
            closeSocket();
            return nullptr;
        }
        startDrain();
        if (phase == Phase::Closed) {
            return nullptr;
        }
    }

    int rc = drain();
    return rc ? getSocketPollInfoHash(xsink, rc) : nullptr;
}

void SocketLingeringClosePollOperation::startDrain() {
    assert(sock->priv->m.trylock());
    qore_socket_private* qsp = qore_socket_private::get(*sock->priv->socket);
    phase = Phase::Drain;
    // data already read from the connection into the socket buffer was not read by the application either
    if (qsp->buflen) {
        discarded += qsp->buflen;
        qsp->buflen = 0;
        qsp->bufoffset = 0;
    }
    // the peer receives the end of the stream after all data sent, while its data can still be received
    if (qsp->shutdown_write_direct()) {
        // the connection is no longer connected, e.g. because it was reset by the peer
        closeSocket();
    }
}

int SocketLingeringClosePollOperation::drain() {
    assert(sock->priv->m.trylock());
    assert(phase == Phase::Drain);
    qore_socket_private* qsp = qore_socket_private::get(*sock->priv->socket);
    char buf[16384];
    for (unsigned loop = 0; loop < max_nonblock_ops; ++loop) {
        if (max_discard && discarded >= max_discard) {
            max_discard_reached = true;
            closeSocket();
            return 0;
        }
        ssize_t rc;
        int e = 0;
        {
            // the descriptor is released before the socket is closed below
            qore_socket_private::IoUseHelper io_use(*qsp);
            rc = ::recv(io_use.getDescriptor(), buf, sizeof(buf), 0);
            if (rc < 0) {
                e = sock_get_error();
            }
        }
        if (rc > 0) {
            discarded += rc;
            continue;
        }
        if (!rc) {
            // the peer closed its side after reading what was sent: the connection closes without a reset
            peer_closed = true;
            closeSocket();
            return 0;
        }
        if (e == EINTR) {
            continue;
        }
        if (e == EAGAIN
#ifdef EWOULDBLOCK
                || e == EWOULDBLOCK
#endif
                ) {
            return SOCK_POLLIN;
        }
        // any other error, such as a reset by the peer, ends the connection
        closeSocket();
        return 0;
    }
    // more data may be available; polling returns immediately in that case
    return SOCK_POLLIN;
}

void SocketLingeringClosePollOperation::closeSocket() {
    assert(sock->priv->m.trylock());
    qore_socket_poll_claim::releaseLocked(this);
    qore_socket_close_from_controller(sock->priv->socket);
    phase = Phase::Closed;
}

QoreValue SocketLingeringClosePollOperation::getOutput() const {
    if (phase != Phase::Closed) {
        return QoreValue();
    }
    // the members have plain int and bool values, so initializing and setting them cannot raise an exception
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclLingeringCloseInfo, &xsink), &xsink);
    h->setKeyValue("discarded", discarded, &xsink);
    h->setKeyValue("peer_closed", peer_closed, &xsink);
    h->setKeyValue("max_discard_reached", max_discard_reached, &xsink);
    assert(!xsink);
    return h.release();
}

const char* SocketLingeringClosePollOperation::getStateImpl() const {
    switch (phase) {
        case Phase::TlsShutdown:
            return "tls-close-notify";
        case Phase::Drain:
            return "draining";
        case Phase::Closed:
            break;
    }
    return "closed";
}

SocketSetupPollOperation::SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, const char* name,
        bool reuseaddr) : SocketPollSocketOperationBase(sock), action(Action::BindUnix), name(name),
        has_name(true), reuseaddr(reuseaddr), socktype(SOCK_STREAM),
        sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    if (qore_socket_parse_bind_name(name, this->name, service, family)) {
        action = Action::BindInet;
        has_service = true;
    }
    init(xsink, true);
}

SocketSetupPollOperation::SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, int port,
        bool reuseaddr) : SocketPollSocketOperationBase(sock), action(Action::BindPort), reuseaddr(reuseaddr),
        port(port), sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    service = std::to_string(port);
    has_service = true;
    socktype = SOCK_STREAM;
    init(xsink, true);
}

SocketSetupPollOperation::SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, const char* iface,
        int port, bool reuseaddr) : SocketPollSocketOperationBase(sock), action(Action::BindInterfacePort),
        name(iface), has_name(true), reuseaddr(reuseaddr), port(port),
        sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    service = std::to_string(port);
    has_service = true;
    socktype = SOCK_STREAM;
    init(xsink, true);
}

SocketSetupPollOperation::SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, const char* name,
        int socktype, int protocol) : SocketPollSocketOperationBase(sock), action(Action::BindUnix), name(name),
        has_name(true), socktype(socktype), protocol(protocol),
        sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    init(xsink, true);
}

SocketSetupPollOperation::SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, const char* name,
        const char* service, bool reuseaddr, int family, int socktype, int protocol)
        : SocketPollSocketOperationBase(sock), action(Action::BindInet), reuseaddr(reuseaddr), family(family),
        socktype(socktype), protocol(protocol), sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    if (name) {
        this->name = name;
        has_name = true;
    }
    if (service) {
        this->service = service;
        has_service = true;
    }
    init(xsink, true);
}

SocketSetupPollOperation::SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, int backlog)
        : SocketPollSocketOperationBase(sock), action(Action::Listen), backlog(backlog) {
    init(xsink, true);
}

SocketSetupPollOperation::SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        ConfigAction config_action, int64 value)
        : SocketPollSocketOperationBase(sock), action(getAction(config_action)), value(value) {
    init(xsink, true);
}

SocketSetupPollOperation::Action SocketSetupPollOperation::getAction(ConfigAction config_action) {
    switch (config_action) {
        case ConfigAction::SetNoDelay:
            return Action::SetNoDelay;
        case ConfigAction::GetNoDelay:
            return Action::GetNoDelay;
        case ConfigAction::SetUserTimeout:
            return Action::SetUserTimeout;
        case ConfigAction::GetUserTimeout:
            return Action::GetUserTimeout;
        case ConfigAction::SetSendTimeout:
            return Action::SetSendTimeout;
        case ConfigAction::SetRecvTimeout:
            return Action::SetRecvTimeout;
        case ConfigAction::GetSendTimeout:
            return Action::GetSendTimeout;
        case ConfigAction::GetRecvTimeout:
            return Action::GetRecvTimeout;
        case ConfigAction::GetPort:
            return Action::GetPort;
        case ConfigAction::SetMaxChunkedBodySize:
            return Action::SetMaxChunkedBodySize;
        case ConfigAction::SetSslVerifyMode:
            return Action::SetSslVerifyMode;
        case ConfigAction::GetSslVerifyMode:
            return Action::GetSslVerifyMode;
        case ConfigAction::GetSslVerifyModeSetting:
            return Action::GetSslVerifyModeSetting;
        case ConfigAction::SetAcceptAllCertificates:
            return Action::SetAcceptAllCertificates;
        case ConfigAction::GetAcceptAllCertificates:
            return Action::GetAcceptAllCertificates;
        case ConfigAction::CaptureRemoteCertificates:
            return Action::CaptureRemoteCertificates;
        case ConfigAction::SetHttp2MaxRequestBodySize:
            return Action::SetHttp2MaxRequestBodySize;
    }
    assert(false);
    return Action::GetNoDelay;
}

bool SocketSetupPollOperation::isConfigAction() const {
    return action == Action::SetNoDelay
        || action == Action::GetNoDelay
        || action == Action::SetUserTimeout
        || action == Action::GetUserTimeout
        || action == Action::SetSendTimeout
        || action == Action::SetRecvTimeout
        || action == Action::GetSendTimeout
        || action == Action::GetRecvTimeout
        || action == Action::GetPort
        || action == Action::SetMaxChunkedBodySize
        || action == Action::SetSslVerifyMode
        || action == Action::GetSslVerifyMode
        || action == Action::GetSslVerifyModeSetting
        || action == Action::SetAcceptAllCertificates
        || action == Action::GetAcceptAllCertificates
        || action == Action::CaptureRemoteCertificates
        || action == Action::SetHttp2MaxRequestBodySize;
}

bool SocketSetupPollOperation::isThreadSafeConfigAction() const {
    return isConfigAction()
        && action != Action::SetSslVerifyMode
        && action != Action::GetSslVerifyMode
        && action != Action::GetSslVerifyModeSetting
        && action != Action::SetAcceptAllCertificates
        && action != Action::GetAcceptAllCertificates
        && action != Action::CaptureRemoteCertificates;
}

void SocketSetupPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    if (defer_init) {
        controller_deferred_tid = q_gettid();
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

int SocketSetupPollOperation::initLocked(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }
    if (isConfigAction()) {
        initialized = true;
        return 0;
    }
    if (!sock->priv->setNonBlockFromAsyncController(xsink, NB_ALL, controller_deferred_tid)) {
        set_non_block = true;
        initialized = true;
        return 0;
    }
    return -1;
}

void SocketSetupPollOperation::clearNonBlockLocked() {
    qore_socket_poll_claim::releaseLocked(this);
}

QoreHashNode* SocketSetupPollOperation::continuePoll(ExceptionSink* xsink) {
    // the operation runs on an I/O thread, so its error number is recorded for the requesting thread; it is cleared
    // first so that an error number left by an earlier operation on the I/O thread is never reported
    sock_set_raw_error(0);
    QoreHashNode* rv = continuePollIntern(xsink);
    if (*xsink || (done && rc < 0)) {
        error_code = sock_get_raw_error();
    }
    return rv;
}

QoreHashNode* SocketSetupPollOperation::continuePollIntern(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);

    if (done) {
        return nullptr;
    }

    if (!initialized && initLocked(xsink)) {
        return nullptr;
    }

    if (sock->priv->checkValid(xsink)) {
        clearNonBlockLocked();
        return nullptr;
    }

    switch (action) {
        case Action::BindPort:
            return continueBindInet(xsink);
        case Action::BindInterfacePort:
            return continueBindInet(xsink);
        case Action::BindUnix:
            rc = qore_socket_bind_unix_direct(sock->priv->socket, name.c_str(), socktype, protocol,
                *sandbox_manager, xsink);
            break;
        case Action::BindInet:
            return continueBindInet(xsink);
        case Action::Listen:
            rc = qore_socket_listen_direct(sock->priv->socket, backlog, xsink);
            break;
        case Action::SetNoDelay:
            rc = qore_socket_set_no_delay_direct(sock->priv->socket, static_cast<int>(value));
            break;
        case Action::GetNoDelay:
            rc = qore_socket_get_no_delay_direct(sock->priv->socket);
            break;
        case Action::SetUserTimeout:
            rc = qore_socket_set_user_timeout_direct(sock->priv->socket, static_cast<int>(value));
            break;
        case Action::GetUserTimeout:
            rc = qore_socket_get_user_timeout_direct(sock->priv->socket);
            break;
        case Action::SetSendTimeout:
            rc = qore_socket_set_socket_timeout_direct(sock->priv->socket, SO_SNDTIMEO, static_cast<int>(value));
            break;
        case Action::SetRecvTimeout:
            rc = qore_socket_set_socket_timeout_direct(sock->priv->socket, SO_RCVTIMEO, static_cast<int>(value));
            break;
        case Action::GetSendTimeout:
            rc = qore_socket_get_socket_timeout_direct(sock->priv->socket, SO_SNDTIMEO);
            break;
        case Action::GetRecvTimeout:
            rc = qore_socket_get_socket_timeout_direct(sock->priv->socket, SO_RCVTIMEO);
            break;
        case Action::GetPort:
            rc = qore_socket_get_port_direct(sock->priv->socket);
            break;
        case Action::SetMaxChunkedBodySize: {
            qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
            sp->max_chunked_body_size.store(value, std::memory_order_relaxed);
            rc = 0;
            break;
        }
        case Action::SetSslVerifyMode: {
            qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
            rc = sp->setSslVerifyMode(static_cast<int>(value), xsink);
            break;
        }
        case Action::GetSslVerifyMode: {
            qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
            rc = sp->ssl_verify_mode;
            break;
        }
        case Action::GetSslVerifyModeSetting: {
            qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
            rc = sp->getSslVerifyModeSetting();
            break;
        }
        case Action::SetAcceptAllCertificates: {
            qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
            rc = sp->acceptAllCertificates(value != 0, xsink);
            break;
        }
        case Action::GetAcceptAllCertificates: {
            qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
            rc = sp->ssl_accept_all_certs ? 1 : 0;
            break;
        }
        case Action::CaptureRemoteCertificates: {
            qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
            rc = sp->ssl_capture_remote_cert ? 1 : 0;
            sp->ssl_capture_remote_cert = value != 0;
            break;
        }
        case Action::SetHttp2MaxRequestBodySize: {
            qore_socket_private* sp = qore_socket_private::get(*sock->priv->socket);
            sp->max_http2_body_size.store(value, std::memory_order_relaxed);
            AutoLocker hal(sp->h2_session_lock);
            if (Http2SessionPtr session = sp->h2_session.get()) {
                session->setMaxRequestBodySize(value);
            }
            rc = 0;
            break;
        }
    }

    clearNonBlockLocked();
    done = true;
    return nullptr;
}

SocketDataAvailablePollOperation::SocketDataAvailablePollOperation(ExceptionSink* xsink, QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock, NB_RECV) {
    init(xsink, false);
}

SocketDataAvailablePollOperation::SocketDataAvailablePollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        bool defer_init) : SocketPollSocketOperationBase(sock, NB_RECV) {
    init(xsink, defer_init);
}

void SocketDataAvailablePollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);
    initLocked(xsink);
}

int SocketDataAvailablePollOperation::initLocked(ExceptionSink* xsink) {
    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    assert(priv->m.trylock());
    if (initialized) {
        return 0;
    }
    if (priv->checkOpen(xsink)) {
        return -1;
    }
    int rc = controller_deferred_init
        ? priv->setNonBlockFromAsyncController(xsink, NB_RECV, controller_deferred_tid)
        : priv->setNonBlock(xsink, NB_RECV);
    if (!rc) {
        set_non_block = true;
        initialized = true;
        return 0;
    }
    return -1;
}

void SocketDataAvailablePollOperation::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        clearNonBlock();
        poll_state.reset();
        sock->deref(xsink);
        delete this;
    }
}

void SocketDataAvailablePollOperation::clearNonBlock() {
    // set_non_block is tested under the socket's lock, in qore_socket_poll_claim::releaseLocked() (qore#8298)
    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);
    qore_socket_poll_claim::releaseLocked(this);
}

bool SocketDataAvailablePollOperation::complete(bool value) {
    qore_socket_poll_claim::releaseLocked(this);
    ready = value;
    return ready;
}

QoreHashNode* SocketDataAvailablePollOperation::continuePoll(ExceptionSink* xsink) {
    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);

    if (ready) {
        return nullptr;
    }

    if (!initialized && initLocked(xsink)) {
        complete(false);
        return nullptr;
    }

    if (priv->checkOpen(xsink)) {
        complete(false);
        return nullptr;
    }

    qore_socket_private* sp = qore_socket_private::get(*priv->socket);
    if (sp->buflen) {
        complete(true);
        return nullptr;
    }

    qore_socket_private::IoUseHelper io_use(*sp);
    if (SSLSocketHelper* ssl = io_use.getSsl()) {
        size_t real_io = 0;
        OptionalNonBlockingHelper nbh(*sp, true, xsink);
        if (*xsink) {
            complete(false);
            return nullptr;
        }
        int rc = ssl->doNonBlockingIo(xsink, "isDataAvailable", sp->rbuf, 1, PEEK, real_io);
        if (*xsink) {
            complete(false);
            return nullptr;
        }
        if (!rc) {
            complete(real_io > 0);
            return nullptr;
        }
        return getSocketPollInfoHash(xsink, rc);
    }

    if (qore_socket_is_accepting(sp)) {
        if (!waiting) {
            waiting = true;
            return getSocketPollInfoHash(xsink, SOCK_POLLIN);
        }

        complete(true);
        return nullptr;
    }

    int data_available = qore_socket_plain_data_available(sp, "isDataAvailable", xsink);
    if (*xsink) {
        complete(false);
        return nullptr;
    }
    if (data_available > 0) {
        complete(true);
        return nullptr;
    }

    waiting = true;
    return getSocketPollInfoHash(xsink, SOCK_POLLIN);
}

SocketSendPollOperation::SocketSendPollOperation(ExceptionSink* xsink, QoreStringNode* data, QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock, NB_SEND), data(data), buf(data->c_str()), size(data->size()) {
    init(xsink, false);
}

SocketSendPollOperation::SocketSendPollOperation(ExceptionSink* xsink, QoreStringNode* data, QoreSocketObject* sock,
        bool defer_init)
        : SocketPollSocketOperationBase(sock, NB_SEND), data(data), buf(data->c_str()), size(data->size()) {
    init(xsink, defer_init);
}

SocketSendPollOperation::SocketSendPollOperation(ExceptionSink* xsink, BinaryNode* data, QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock, NB_SEND), data(data), buf(reinterpret_cast<const char*>(data->getPtr())),
        size(data->size()) {
    init(xsink, false);
}

SocketSendPollOperation::SocketSendPollOperation(ExceptionSink* xsink, BinaryNode* data, QoreSocketObject* sock,
        bool defer_init)
        : SocketPollSocketOperationBase(sock, NB_SEND), data(data), buf(reinterpret_cast<const char*>(data->getPtr())),
        size(data->size()) {
    init(xsink, defer_init);
}

void SocketSendPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

int SocketSendPollOperation::initLocked(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());

    if (initialized) {
        return 0;
    }
    // throw an exception and exit if the object is no longer open or valid
    if (sock->priv->checkOpen(xsink)) {
        return -1;
    }

    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_SEND, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink, NB_SEND);
    if (!rc) {
        poll_state.reset(sock->priv->socket->startSend(xsink, buf, size));
        if (!poll_state) {
            sock->priv->clearNonBlock(NB_SEND);
        } else {
            set_non_block = true;
            initialized = true;
        }
    }
    return *xsink || !poll_state ? -1 : 0;
}

bool SocketSendPollOperation::abortNeedsClose() const {
    if (poll_state) {
        assert(dynamic_cast<SocketSendPollState*>(poll_state.get()));
        return static_cast<SocketSendPollState*>(poll_state.get())->started();
    }
    return true;
}

QoreHashNode* SocketSendPollOperation::continuePoll(ExceptionSink* xsink) {
    return qore_socket_poll_events_ops::continuePollImpl(this, xsink, nullptr);
}

int qore_socket_poll_events_ops::continuePollEvents(SocketSendPollOperation* b, ExceptionSink* xsink) {
    int events = 0;
    continuePollImpl(b, xsink, &events);
    return events;
}

QoreHashNode* qore_socket_poll_events_ops::continuePollImpl(SocketSendPollOperation* b, ExceptionSink* xsink, int* events) {
    AutoLocker al(b->sock->priv->m);

    if (!b->initialized) {
        if (b->initLocked(xsink)) {
            return nullptr;
        }
    } else if (b->sock->priv->checkOpen(xsink)) {
        return nullptr;
    }

    if (!b->poll_state) {
        return nullptr;
    }

#ifdef DEBUG
    // tests hold the write here, with the socket's lock held, until the connection is shut down or reset
    if (qore_dbg_socket_send_hook_t hook = qore_dbg_socket_send_hook.load()) {
        hook(b->sock->getPollableDescriptor());
    }
#endif

    // see if we are able to continue
    int rc = b->poll_state->continuePoll(xsink);
    //printd(5, "SocketConnectPollOperation::continuePoll() state: %s rc: %d (exp: %d)\n", getStateImpl(), rc,
    //    (int)*xsink);
    if (*xsink || !rc) {
        if (*xsink) {
            assert(dynamic_cast<SocketSendPollState*>(b->poll_state.get()));
            b->failed_bytes_sent = static_cast<SocketSendPollState*>(b->poll_state.get())->getBytesSent();
        }
        // release the AbstractPollState value
        b->poll_state.reset();
        qore_socket_poll_claim::releaseLocked(b);
        if (!*xsink) {
            b->sent = true;
        }
        return nullptr;
    }
    if (events) {
        *events = rc;
        return nullptr;
    }
    return b->getSocketPollInfoHash(xsink, rc);
}

SocketSendInputStreamPollOperation::SocketSendInputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        InputStream* input_stream, QoreObject* input_stream_obj, int64 size, int timeout_ms, bool emit_data_events)
        : SocketPollSocketOperationBase(sock, NB_SEND), input_stream(input_stream), input_stream_obj(input_stream_obj),
          size(size), timeout_ms(timeout_ms), emit_data_events(emit_data_events) {
    init(xsink, false);
}

SocketSendInputStreamPollOperation::SocketSendInputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        InputStream* input_stream, QoreObject* input_stream_obj, int64 size, int timeout_ms, bool emit_data_events,
        bool defer_init)
        : SocketPollSocketOperationBase(sock, NB_SEND), input_stream(input_stream), input_stream_obj(input_stream_obj),
          size(size), timeout_ms(timeout_ms), emit_data_events(emit_data_events) {
    init(xsink, defer_init);
}

void SocketSendInputStreamPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (!input_stream->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-SEND-ERROR", "InputStream is not I/O thread safe");
        return;
    }

    stream_fd = qore_input_stream_pollable_descriptor(*input_stream, "SOCKET-SEND-ERROR", xsink);
    if (*xsink) {
        return;
    }
    is_pollable = stream_fd >= 0;

    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

int SocketSendInputStreamPollOperation::initLocked(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }

    if (sock->priv->checkOpen(xsink)) {
        return -1;
    }

    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_SEND, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink, NB_SEND);
    if (!rc) {
        set_non_block = true;
        initialized = true;
        return 0;
    }
    return -1;
}

QoreHashNode* SocketSendInputStreamPollOperation::getPollInfo(ExceptionSink* xsink, int events, bool stream_wait) {
    int64 poll_timeout_ms = -1;
    if (timeout_ms >= 0) {
        // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
        int64 now_ms = q_get_monotonic_us() / 1000;
        if (!wait_deadline_ms) {
            wait_deadline_ms = now_ms + timeout_ms;
        }
        poll_timeout_ms = wait_deadline_ms - now_ms;
        if (poll_timeout_ms < 0) {
            poll_timeout_ms = 0;
        }
    }

    QoreHashNode* raw_info = nullptr;
    if (stream_wait && is_pollable && stream_fd >= 0) {
        std::vector<std::pair<int, int>> extra_fds{{stream_fd, SOCK_POLLIN}};
        raw_info = getSocketPollInfoHash(xsink, 0, extra_fds);
    } else {
        raw_info = getSocketPollInfoHash(xsink, events);
    }
    if (!raw_info) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> info(raw_info, xsink);
    if (poll_timeout_ms >= 0) {
        info->setKeyValue("poll_timeout_ms", poll_timeout_ms, xsink);
    }
    return info.release();
}

int64 SocketSendInputStreamPollOperation::getNextChunkSize() const {
    if (size < 0) {
        return DEFAULT_SOCKET_BUFSIZE;
    }
    return QORE_MIN(size - bytes_sent, (int64)DEFAULT_SOCKET_BUFSIZE);
}

void SocketSendInputStreamPollOperation::complete(ExceptionSink* xsink) {
    if (input_stream) {
        stream_claim.release(*input_stream, xsink);
        if (*xsink) {
            phase = Phase::Error;
            return;
        }
    }
    input_stream = nullptr;
    phase = Phase::Done;
    qore_socket_poll_claim::releaseLocked(this);
}

bool SocketSendInputStreamPollOperation::checkTimeout(ExceptionSink* xsink) {
    if (wait_deadline_ms <= 0) {
        return false;
    }
    // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
    int64 now_ms = q_get_monotonic_us() / 1000;
    if (now_ms < wait_deadline_ms) {
        return false;
    }
    xsink->raiseException("SOCKET-TIMEOUT", "socket operation timed out");
    phase = Phase::Error;
    return true;
}

void SocketSendInputStreamPollOperation::clearTimeout() {
    wait_deadline_ms = 0;
}

QoreHashNode* SocketSendInputStreamPollOperation::continuePoll(ExceptionSink* xsink) {
    QoreHashNode* rv = continuePollIntern(xsink);
    // a failed operation releases the stream in the thread that holds it, as the stream cannot be
    // released from another thread
    if ((*xsink || phase == Phase::Error) && input_stream) {
        // the error of the operation is reported; an error releasing the stream cannot be handled further
        ExceptionSink release_xsink;
        stream_claim.release(*input_stream, &release_xsink);
        release_xsink.clear();
        input_stream = nullptr;
    }
    return rv;
}

QoreHashNode* SocketSendInputStreamPollOperation::continuePollIntern(ExceptionSink* xsink) {
    if (stream_claim.startClaim()) {
        if (input_stream) {
            stream_claim.claim(*input_stream, xsink);
            if (*xsink) {
                phase = Phase::Error;
                return nullptr;
            }
        }
    }

    AutoLocker al(sock->priv->m);
    if (!initialized && initLocked(xsink)) {
        phase = Phase::Error;
        return nullptr;
    }
    if (sock->priv->checkOpen(xsink)) {
        phase = Phase::Error;
        return nullptr;
    }
    if (checkTimeout(xsink)) {
        return nullptr;
    }

    unsigned loop = 0;
    while (true) {
        switch (phase) {
            case Phase::ReadChunk: {
                if (size >= 0 && bytes_sent >= size) {
                    complete(xsink);
                    return nullptr;
                }

                int64 chunk_size = getNextChunkSize();
                if (chunk_size <= 0) {
                    complete(xsink);
                    return nullptr;
                }

                if (is_pollable) {
                    assert(stream_fd >= 0);
                    int poll_rv = qore_socket_poll_fd_now(stream_fd, POLLIN, "SOCKET-SEND-ERROR", "stream",
                        xsink);
                    if (poll_rv < 0) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                    if (poll_rv == 0) {
                        return getPollInfo(xsink, SOCK_POLLIN, true);
                    }

                    SimpleRefHolder<BinaryNode> chunk(new BinaryNode);
                    chunk->preallocate(chunk_size);
                    int64 count = input_stream->readNonBlock(
                        const_cast<void*>(chunk->getPtr()), chunk_size, xsink);
                    if (*xsink) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                    if (count <= 0) {
                        if (size >= 0) {
                            xsink->raiseException("SOCKET-SEND-ERROR", "Unexpected end of stream");
                            phase = Phase::Error;
                            return nullptr;
                        }
                        complete(xsink);
                        return nullptr;
                    }
                    chunk->setSize(count);
                    current_chunk = chunk.release();
                    clearTimeout();
                } else {
                    current_chunk = input_stream->readHelper(chunk_size, xsink);
                    if (*xsink) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                    if (!current_chunk) {
                        if (size >= 0) {
                            xsink->raiseException("SOCKET-SEND-ERROR", "Unexpected end of stream");
                            phase = Phase::Error;
                            return nullptr;
                        }
                        complete(xsink);
                        return nullptr;
                    }
                    clearTimeout();
                }

                phase = Phase::SendChunk;
                continue;
            }

            case Phase::SendChunk: {
                if (!poll_state) {
                    poll_state.reset(sock->priv->socket->startSend(xsink,
                        reinterpret_cast<const char*>(current_chunk->getPtr()), current_chunk->size()));
                    if (*xsink || !poll_state) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                }

                SocketSendPollState* send_state = static_cast<SocketSendPollState*>(poll_state.get());
                size_t sent_before = send_state->getBytesSent();
                int rc = poll_state->continuePoll(xsink);
                socket_data_sent |= send_state->started();
                if (*xsink) {
                    phase = Phase::Error;
                    poll_state.reset();
                    return nullptr;
                }
                if (send_state->getBytesSent() > sent_before) {
                    socket_data_sent = true;
                    clearTimeout();
                }
                if (rc) {
                    return getPollInfo(xsink, rc);
                }

                poll_state.reset();
                bytes_sent += current_chunk->size();
                if (emit_data_events) {
                    qore_socket_private::get(*sock->priv->socket)->do_data_event(
                        QORE_EVENT_SOCKET_DATA_SENT, QORE_SOURCE_SOCKET, **current_chunk);
                }
                current_chunk = nullptr;
                // the next chunk is processed when the operation continues, as the current one is done
                phase = Phase::ReadChunk;
                if (++loop >= max_nonblock_ops && (size < 0 || bytes_sent < size)) {
                    return getPollInfo(xsink, SOCK_POLLOUT);
                }
                continue;
            }

            case Phase::Done:
            case Phase::Error:
                return nullptr;
        }
    }
}

SocketSendHttpChunkedInputStreamPollOperation::SocketSendHttpChunkedInputStreamPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock, InputStream* input_stream, QoreObject* input_stream_obj, size_t max_chunk_size,
        int timeout_ms, bool send_terminal_chunk, int source)
        : SocketPollSocketOperationBase(sock, NB_SEND), input_stream(input_stream), input_stream_obj(input_stream_obj),
          max_chunk_size(max_chunk_size), timeout_ms(timeout_ms), send_terminal_chunk(send_terminal_chunk),
          source(source) {
    init(xsink, false);
}

SocketSendHttpChunkedInputStreamPollOperation::SocketSendHttpChunkedInputStreamPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock, InputStream* input_stream, QoreObject* input_stream_obj, size_t max_chunk_size,
        int timeout_ms, bool send_terminal_chunk, int source, bool defer_init)
        : SocketPollSocketOperationBase(sock, NB_SEND), input_stream(input_stream), input_stream_obj(input_stream_obj),
          max_chunk_size(max_chunk_size), timeout_ms(timeout_ms), send_terminal_chunk(send_terminal_chunk),
          source(source) {
    init(xsink, defer_init);
}

void SocketSendHttpChunkedInputStreamPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (!input_stream->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-SEND-ERROR", "InputStream is not I/O thread safe");
        return;
    }
    if (!max_chunk_size) {
        xsink->raiseException("SOCKET-SEND-ERROR", "HTTP chunk size must be greater than 0");
        return;
    }

    stream_fd = qore_input_stream_pollable_descriptor(*input_stream, "SOCKET-SEND-ERROR", xsink);
    if (*xsink) {
        return;
    }
    is_pollable = stream_fd >= 0;

    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

int SocketSendHttpChunkedInputStreamPollOperation::initLocked(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }

    if (sock->priv->checkOpen(xsink)) {
        return -1;
    }

    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_SEND, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink, NB_SEND);
    if (!rc) {
        set_non_block = true;
        initialized = true;
        return 0;
    }
    return -1;
}

QoreHashNode* SocketSendHttpChunkedInputStreamPollOperation::getPollInfo(ExceptionSink* xsink, int events,
        bool stream_wait) {
    int64 poll_timeout_ms = -1;
    if (timeout_ms >= 0) {
        // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
        int64 now_ms = q_get_monotonic_us() / 1000;
        if (!wait_deadline_ms) {
            wait_deadline_ms = now_ms + timeout_ms;
        }
        poll_timeout_ms = wait_deadline_ms - now_ms;
        if (poll_timeout_ms < 0) {
            poll_timeout_ms = 0;
        }
    }

    QoreHashNode* raw_info = nullptr;
    if (stream_wait && is_pollable && stream_fd >= 0) {
        std::vector<std::pair<int, int>> extra_fds{{stream_fd, SOCK_POLLIN}};
        raw_info = getSocketPollInfoHash(xsink, 0, extra_fds);
    } else {
        raw_info = getSocketPollInfoHash(xsink, events);
    }
    if (!raw_info) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> info(raw_info, xsink);
    if (poll_timeout_ms >= 0) {
        info->setKeyValue("poll_timeout_ms", poll_timeout_ms, xsink);
    }
    return info.release();
}

void SocketSendHttpChunkedInputStreamPollOperation::complete(ExceptionSink* xsink) {
    if (input_stream) {
        stream_claim.release(*input_stream, xsink);
        if (*xsink) {
            phase = Phase::Error;
            return;
        }
    }
    input_stream = nullptr;
    phase = Phase::Done;
    qore_socket_poll_claim::releaseLocked(this);
}

bool SocketSendHttpChunkedInputStreamPollOperation::checkTimeout(ExceptionSink* xsink) {
    if (wait_deadline_ms <= 0) {
        return false;
    }
    // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
    int64 now_ms = q_get_monotonic_us() / 1000;
    if (now_ms < wait_deadline_ms) {
        return false;
    }
    xsink->raiseException("SOCKET-TIMEOUT", "socket operation timed out");
    phase = Phase::Error;
    return true;
}

void SocketSendHttpChunkedInputStreamPollOperation::clearTimeout() {
    wait_deadline_ms = 0;
}

QoreHashNode* SocketSendHttpChunkedInputStreamPollOperation::continuePoll(ExceptionSink* xsink) {
    QoreHashNode* rv = continuePollIntern(xsink);
    // a failed operation releases the stream in the thread that holds it, as the stream cannot be
    // released from another thread
    if ((*xsink || phase == Phase::Error) && input_stream) {
        // the error of the operation is reported; an error releasing the stream cannot be handled further
        ExceptionSink release_xsink;
        stream_claim.release(*input_stream, &release_xsink);
        release_xsink.clear();
        input_stream = nullptr;
    }
    return rv;
}

QoreHashNode* SocketSendHttpChunkedInputStreamPollOperation::continuePollIntern(ExceptionSink* xsink) {
    if (stream_claim.startClaim()) {
        if (input_stream) {
            stream_claim.claim(*input_stream, xsink);
            if (*xsink) {
                phase = Phase::Error;
                return nullptr;
            }
        }
    }

    AutoLocker al(sock->priv->m);
    if (!initialized && initLocked(xsink)) {
        phase = Phase::Error;
        return nullptr;
    }
    if (sock->priv->checkOpen(xsink)) {
        phase = Phase::Error;
        return nullptr;
    }
    if (checkTimeout(xsink)) {
        return nullptr;
    }

    unsigned loop = 0;
    while (true) {
        switch (phase) {
            case Phase::ReadChunk: {
                SimpleRefHolder<BinaryNode> chunk;

                if (is_pollable) {
                    assert(stream_fd >= 0);
                    int poll_rv = qore_socket_poll_fd_now(stream_fd, POLLIN, "SOCKET-SEND-ERROR", "stream",
                        xsink);
                    if (poll_rv < 0) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                    if (poll_rv == 0) {
                        return getPollInfo(xsink, SOCK_POLLIN, true);
                    }

                    chunk = new BinaryNode;
                    chunk->preallocate(max_chunk_size);
                    int64 count = input_stream->readNonBlock(
                        const_cast<void*>(chunk->getPtr()), max_chunk_size, xsink);
                    if (*xsink) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                    if (count <= 0) {
                        chunk = nullptr;
                    } else {
                        chunk->setSize(count);
                    }
                } else {
                    chunk = input_stream->readHelper(max_chunk_size, xsink);
                    if (*xsink) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                }

                if (!chunk || !chunk->size()) {
                    if (!send_terminal_chunk) {
                        complete(xsink);
                        return nullptr;
                    }

                    SimpleRefHolder<BinaryNode> terminal(new BinaryNode);
                    terminal->append("0\r\n\r\n", 5);
                    current_chunk = terminal.release();
                    current_data_offset = 0;
                    current_data_size = 0;
                    current_terminal_chunk = true;
                } else {
                    QoreString prefix;
                    prefix.sprintf(QLLX "\r\n", static_cast<unsigned long long>(chunk->size()));

                    SimpleRefHolder<BinaryNode> framed(new BinaryNode);
                    framed->append(prefix.c_str(), prefix.size());
                    framed->append(chunk->getPtr(), chunk->size());
                    framed->append("\r\n", 2);

                    current_data_offset = prefix.size();
                    current_data_size = chunk->size();
                    current_terminal_chunk = false;
                    current_chunk = framed.release();
                }

                clearTimeout();
                phase = Phase::SendChunk;
                continue;
            }

            case Phase::SendChunk: {
                if (!poll_state) {
                    poll_state.reset(sock->priv->socket->startSend(xsink,
                        reinterpret_cast<const char*>(current_chunk->getPtr()), current_chunk->size()));
                    if (*xsink || !poll_state) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                }

                SocketSendPollState* send_state = static_cast<SocketSendPollState*>(poll_state.get());
                size_t sent_before = send_state->getBytesSent();
                int rc = poll_state->continuePoll(xsink);
                socket_data_sent |= send_state->started();
                if (*xsink) {
                    phase = Phase::Error;
                    poll_state.reset();
                    return nullptr;
                }
                if (send_state->getBytesSent() > sent_before) {
                    socket_data_sent = true;
                    clearTimeout();
                }
                if (rc) {
                    return getPollInfo(xsink, rc);
                }

                poll_state.reset();
                if (current_data_size) {
                    sock->priv->doDataEvent(QORE_EVENT_HTTP_CHUNKED_DATA_SENT, source,
                        static_cast<const char*>(current_chunk->getPtr()) + current_data_offset,
                        current_data_size);
                }
                bool terminal = current_terminal_chunk;
                current_chunk = nullptr;
                current_data_offset = 0;
                current_data_size = 0;
                current_terminal_chunk = false;

                if (terminal) {
                    complete(xsink);
                    return nullptr;
                }

                // the next chunk is processed when the operation continues, as the current one is done
                phase = Phase::ReadChunk;
                if (++loop >= max_nonblock_ops) {
                    return getPollInfo(xsink, SOCK_POLLOUT);
                }
                continue;
            }

            case Phase::Done:
            case Phase::Error:
                return nullptr;
        }
    }
}

SocketRecvOutputStreamPollOperation::SocketRecvOutputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        OutputStream* output_stream, QoreObject* output_stream_obj, int64 size, int timeout_ms,
        bool emit_data_events)
        : SocketPollSocketOperationBase(sock, NB_RECV), output_stream(output_stream),
          output_stream_obj(output_stream_obj), size(size), timeout_ms(timeout_ms),
          emit_data_events(emit_data_events) {
    init(xsink, false);
}

SocketRecvOutputStreamPollOperation::SocketRecvOutputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        OutputStream* output_stream, QoreObject* output_stream_obj, int64 size, int timeout_ms,
        bool emit_data_events, bool defer_init)
        : SocketPollSocketOperationBase(sock, NB_RECV), output_stream(output_stream),
          output_stream_obj(output_stream_obj), size(size), timeout_ms(timeout_ms),
          emit_data_events(emit_data_events) {
    init(xsink, defer_init);
}

void SocketRecvOutputStreamPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (!output_stream->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-RECV-ERROR", "OutputStream is not I/O thread safe");
        return;
    }

    output_fd = qore_output_stream_pollable_descriptor(*output_stream, "SOCKET-RECV-ERROR", xsink);
    if (*xsink) {
        return;
    }
    is_pollable = output_fd >= 0;

    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

int SocketRecvOutputStreamPollOperation::initLocked(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }

    if (sock->priv->checkOpen(xsink)) {
        return -1;
    }

    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_RECV, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink, NB_RECV);
    if (!rc) {
        set_non_block = true;
        initialized = true;
        return 0;
    }
    return -1;
}

QoreHashNode* SocketRecvOutputStreamPollOperation::getPollInfo(ExceptionSink* xsink, int events, bool output_wait) {
    int64 poll_timeout_ms = -1;
    if (timeout_ms >= 0) {
        // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
        int64 now_ms = q_get_monotonic_us() / 1000;
        if (!wait_deadline_ms) {
            wait_deadline_ms = now_ms + timeout_ms;
        }
        poll_timeout_ms = wait_deadline_ms - now_ms;
        if (poll_timeout_ms < 0) {
            poll_timeout_ms = 0;
        }
    }

    QoreHashNode* raw_info = nullptr;
    if (output_wait && is_pollable && output_fd >= 0) {
        std::vector<std::pair<int, int>> extra_fds{{output_fd, SOCK_POLLOUT}};
        raw_info = getSocketPollInfoHash(xsink, 0, extra_fds);
    } else {
        raw_info = getSocketPollInfoHash(xsink, events);
    }
    if (!raw_info) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> info(raw_info, xsink);
    if (poll_timeout_ms >= 0) {
        info->setKeyValue("poll_timeout_ms", poll_timeout_ms, xsink);
    }
    return info.release();
}

int64 SocketRecvOutputStreamPollOperation::getNextChunkSize() const {
    if (size < 0) {
        return DEFAULT_SOCKET_BUFSIZE;
    }
    return QORE_MIN(size - bytes_received, (int64)DEFAULT_SOCKET_BUFSIZE);
}

void SocketRecvOutputStreamPollOperation::complete(ExceptionSink* xsink) {
    if (output_stream) {
        stream_claim.release(*output_stream, xsink);
        if (*xsink) {
            phase = Phase::Error;
            return;
        }
    }
    output_stream = nullptr;
    phase = Phase::Done;
    qore_socket_poll_claim::releaseLocked(this);
}

bool SocketRecvOutputStreamPollOperation::checkTimeout(ExceptionSink* xsink) {
    if (wait_deadline_ms <= 0) {
        return false;
    }
    // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
    int64 now_ms = q_get_monotonic_us() / 1000;
    if (now_ms < wait_deadline_ms) {
        return false;
    }
    xsink->raiseException("SOCKET-TIMEOUT", "socket operation timed out");
    phase = Phase::Error;
    return true;
}

void SocketRecvOutputStreamPollOperation::clearTimeout() {
    wait_deadline_ms = 0;
}

QoreHashNode* SocketRecvOutputStreamPollOperation::continuePoll(ExceptionSink* xsink) {
    QoreHashNode* rv = continuePollIntern(xsink);
    // a failed operation releases the stream in the thread that holds it, as the stream cannot be
    // released from another thread
    if ((*xsink || phase == Phase::Error) && output_stream) {
        // the error of the operation is reported; an error releasing the stream cannot be handled further
        ExceptionSink release_xsink;
        stream_claim.release(*output_stream, &release_xsink);
        release_xsink.clear();
        output_stream = nullptr;
    }
    return rv;
}

QoreHashNode* SocketRecvOutputStreamPollOperation::continuePollIntern(ExceptionSink* xsink) {
    if (stream_claim.startClaim()) {
        if (output_stream) {
            stream_claim.claim(*output_stream, xsink);
            if (*xsink) {
                phase = Phase::Error;
                return nullptr;
            }
        }
    }

    AutoLocker al(sock->priv->m);
    if (!initialized && initLocked(xsink)) {
        phase = Phase::Error;
        return nullptr;
    }
    if (phase == Phase::RecvChunk && size < 0 && bytes_received > 0 && !sock->priv->socket->isOpen()) {
        complete(xsink);
        return nullptr;
    }
    if (sock->priv->checkOpen(xsink)) {
        phase = Phase::Error;
        return nullptr;
    }
    if (checkTimeout(xsink)) {
        return nullptr;
    }

    unsigned loop = 0;
    while (true) {
        switch (phase) {
            case Phase::RecvChunk: {
                if (size >= 0 && bytes_received >= size) {
                    complete(xsink);
                    return nullptr;
                }

                int64 chunk_size = getNextChunkSize();
                if (chunk_size <= 0) {
                    complete(xsink);
                    return nullptr;
                }

                if (!poll_state) {
                    poll_state.reset(sock->priv->socket->startRecvSome(xsink, static_cast<size_t>(chunk_size)));
                    if (*xsink || !poll_state) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                }

                int rc = poll_state->continuePoll(xsink);
                if (*xsink) {
                    phase = Phase::Error;
                    poll_state.reset();
                    return nullptr;
                }
                if (rc) {
                    return getPollInfo(xsink, rc);
                }

                SimpleRefHolder<BinaryNode> chunk(poll_state->takeOutput().get<BinaryNode>());
                poll_state.reset();
                if (!chunk || !chunk->size()) {
                    if (size >= 0) {
                        xsink->raiseException("SOCKET-RECV-ERROR", "Unexpected end of stream");
                        phase = Phase::Error;
                        return nullptr;
                    }
                    complete(xsink);
                    return nullptr;
                }

                bytes_received += chunk->size();
                if (emit_data_events) {
                    qore_socket_private::get(*sock->priv->socket)->do_data_event(
                        QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **chunk);
                }
                current_chunk = chunk.release();
                write_offset = 0;
                clearTimeout();
                phase = Phase::WriteChunk;
                continue;
            }

            case Phase::WriteChunk: {
                while (write_offset < current_chunk->size()) {
                    if (is_pollable) {
                        assert(output_fd >= 0);
                        int poll_rv = qore_socket_poll_fd_now(output_fd, POLLOUT, "SOCKET-RECV-ERROR",
                            "output stream", xsink);
                        if (poll_rv < 0) {
                            phase = Phase::Error;
                            return nullptr;
                        }
                        if (poll_rv == 0) {
                            return getPollInfo(xsink, SOCK_POLLIN, true);
                        }
                    }

                    const char* ptr = reinterpret_cast<const char*>(current_chunk->getPtr()) + write_offset;
                    size_t remaining = current_chunk->size() - write_offset;
                    int64 written = output_stream->writeNonBlock(ptr, remaining, xsink);
                    if (*xsink || written < 0) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                    if (!written) {
                        return getPollInfo(xsink, SOCK_POLLIN, true);
                    }

                    write_offset += static_cast<size_t>(written);
                    clearTimeout();
                    if (++loop >= max_nonblock_ops && write_offset < current_chunk->size()) {
                        return getPollInfo(xsink, SOCK_POLLIN, true);
                    }
                }

                current_chunk = nullptr;
                write_offset = 0;
                // the next chunk is processed when the operation continues, as the current one is done
                phase = Phase::RecvChunk;
                if (++loop >= max_nonblock_ops && (size < 0 || bytes_received < size)) {
                    return getPollInfo(xsink, SOCK_POLLIN);
                }
                continue;
            }

            case Phase::Done:
            case Phase::Error:
                return nullptr;
        }
    }
}

SocketWriteOutputStreamPollOperation::SocketWriteOutputStreamPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock, OutputStream* output_stream, QoreObject* output_stream_obj, BinaryNode* data,
        int timeout_ms)
        : sock(sock), output_stream(output_stream), output_stream_obj(output_stream_obj), data(data),
          timeout_ms(timeout_ms) {
    if (!output_stream->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-WRITE-ERROR", "OutputStream is not I/O thread safe");
        return;
    }

    output_fd = qore_output_stream_pollable_descriptor(output_stream, "SOCKET-WRITE-ERROR", xsink);
    if (*xsink) {
        return;
    }
    is_pollable = output_fd >= 0;
}

QoreHashNode* SocketWriteOutputStreamPollOperation::getPollInfo(ExceptionSink* xsink) {
    int64 poll_timeout_ms = -1;
    if (timeout_ms >= 0) {
        // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
        int64 now_ms = q_get_monotonic_us() / 1000;
        if (!wait_deadline_ms) {
            wait_deadline_ms = now_ms + timeout_ms;
        }
        poll_timeout_ms = wait_deadline_ms - now_ms;
        if (poll_timeout_ms < 0) {
            poll_timeout_ms = 0;
        }
    }

    QoreHashNode* raw_info = nullptr;
    if (is_pollable && output_fd >= 0) {
        std::vector<std::pair<int, int>> extra_fds{{output_fd, SOCK_POLLOUT}};
        raw_info = getSocketPollInfoHash(xsink, 0, extra_fds);
    } else {
        raw_info = getSocketPollInfoHash(xsink, SOCK_POLLIN);
    }
    if (!raw_info) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> info(raw_info, xsink);
    if (poll_timeout_ms >= 0) {
        info->setKeyValue("poll_timeout_ms", poll_timeout_ms, xsink);
    }
    return info.release();
}

void SocketWriteOutputStreamPollOperation::complete(ExceptionSink* xsink) {
    if (output_stream) {
        stream_claim.release(*output_stream, xsink);
        if (*xsink) {
            phase = Phase::Error;
            return;
        }
    }
    output_stream = nullptr;
    data = nullptr;
    phase = Phase::Done;
}

bool SocketWriteOutputStreamPollOperation::checkTimeout(ExceptionSink* xsink) {
    if (wait_deadline_ms <= 0) {
        return false;
    }
    // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
    int64 now_ms = q_get_monotonic_us() / 1000;
    if (now_ms < wait_deadline_ms) {
        return false;
    }
    xsink->raiseException("SOCKET-TIMEOUT", "socket operation timed out");
    phase = Phase::Error;
    return true;
}

void SocketWriteOutputStreamPollOperation::clearTimeout() {
    wait_deadline_ms = 0;
}

QoreHashNode* SocketWriteOutputStreamPollOperation::continuePoll(ExceptionSink* xsink) {
    QoreHashNode* rv = continuePollIntern(xsink);
    // a failed operation releases the stream in the thread that holds it, as the stream cannot be
    // released from another thread
    if ((*xsink || phase == Phase::Error) && output_stream) {
        // the error of the operation is reported; an error releasing the stream cannot be handled further
        ExceptionSink release_xsink;
        stream_claim.release(*output_stream, &release_xsink);
        release_xsink.clear();
        output_stream = nullptr;
    }
    return rv;
}

QoreHashNode* SocketWriteOutputStreamPollOperation::continuePollIntern(ExceptionSink* xsink) {
    if (stream_claim.startClaim()) {
        if (output_stream) {
            stream_claim.claim(*output_stream, xsink);
            if (*xsink) {
                phase = Phase::Error;
                return nullptr;
            }
        }
    }

    if (checkTimeout(xsink)) {
        return nullptr;
    }

    unsigned loop = 0;
    while (phase == Phase::Write && write_offset < data->size()) {
        if (is_pollable) {
            assert(output_fd >= 0);
            int poll_rv = qore_socket_poll_fd_now(output_fd, POLLOUT, "SOCKET-WRITE-ERROR", "output stream",
                xsink);
            if (poll_rv < 0) {
                phase = Phase::Error;
                return nullptr;
            }
            if (!poll_rv) {
                return getPollInfo(xsink);
            }
        }

        const char* ptr = reinterpret_cast<const char*>(data->getPtr()) + write_offset;
        size_t remaining = data->size() - write_offset;
        int64 written = output_stream->writeNonBlock(ptr, remaining, xsink);
        if (*xsink || written < 0) {
            phase = Phase::Error;
            return nullptr;
        }
        if (!written) {
            return getPollInfo(xsink);
        }

        write_offset += static_cast<size_t>(written);
        clearTimeout();
        if (++loop >= max_nonblock_ops && write_offset < data->size()) {
            return getPollInfo(xsink);
        }
    }

    complete(xsink);
    return nullptr;
}

QoreHashNode* SocketRecvPollOperationBase::continuePoll(ExceptionSink* xsink) {
    return qore_socket_poll_events_ops::continuePollImpl(this, xsink, nullptr);
}

int qore_socket_poll_events_ops::continuePollEvents(SocketRecvPollOperationBase* b, ExceptionSink* xsink) {
    int events = 0;
    continuePollImpl(b, xsink, &events);
    return events;
}

QoreHashNode* qore_socket_poll_events_ops::continuePollImpl(SocketRecvPollOperationBase* b, ExceptionSink* xsink, int* events) {
    AutoLocker al(b->sock->priv->m);

    if (!b->initialized) {
        if (b->initPollState(xsink)) {
            return nullptr;
        }
    } else if (b->sock->priv->checkOpen(xsink)) {
        return nullptr;
    }

    if (!b->poll_state) {
        return nullptr;
    }

    // see if we are able to continue
    int rc = b->poll_state->continuePoll(xsink);
    //printd(5, "SocketRecvPollOperation::continuePoll() state: %s rc: %d (exp: %d)\n", getStateImpl(), rc,
    //    (int)*xsink);
    if (!rc) {
        // get output data
        SimpleRefHolder<BinaryNode> d(b->poll_state->takeOutput().get<BinaryNode>());
        bool ok = true;
        if (b->to_string) {
            size_t len = d->size();
            char* buf = reinterpret_cast<char*>(d->giveBuffer());
            char* nbuf = reinterpret_cast<char*>(q_realloc(buf, len + 1));
            if (!nbuf) {
                // the size read can come from the peer (issue 7417)
                qore_socket_raise_recv_string_memory_error(xsink, len);
                ok = false;
            } else {
                nbuf[len] = '\0';
                b->data = new QoreStringNode(nbuf, len, len + 1, b->sock->getEncoding());
            }
        } else {
            b->data = d.release();
        }
        if (ok) {
            b->received = true;
        }
    }
    if (*xsink || !rc) {
        // release the AbstractPollState value
        b->poll_state.reset();
        qore_socket_poll_claim::releaseLocked(b);
        return nullptr;
    }
    if (events) {
        *events = rc;
        return nullptr;
    }
    return b->getSocketPollInfoHash(xsink, rc);
}

int SocketRecvPollOperationBase::initPollState(ExceptionSink* xsink) {
    xsink->raiseException("SOCKET-RECV-ERROR", "missing receive poll state initializer");
    return -1;
}

int SocketRecvPollOperationBase::initIntern(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());

    // throw an exception and exit if the object is no longer open or valid
    if (sock->priv->checkOpen(xsink)) {
        return -1;
    }

    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_RECV, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink, NB_RECV);
    if (rc) {
        return -1;
    }

    set_non_block = true;
    return 0;
}

SocketRecvDataPollOperation::SocketRecvDataPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool to_string)
        : SocketRecvPollOperationBase(sock, to_string) {
    init(xsink, false);
}

SocketRecvDataPollOperation::SocketRecvDataPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        bool to_string, bool defer_init) : SocketRecvPollOperationBase(sock, to_string) {
    init(xsink, defer_init);
}

void SocketRecvDataPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);
    initPollState(xsink);
}

int SocketRecvDataPollOperation::initPollState(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }
    if (initIntern(xsink)) {
        return -1;
    }

    poll_state.reset(sock->priv->socket->startRecvPacket(xsink));
    if (*xsink) {
        qore_socket_poll_claim::releaseLocked(this);
        return -1;
    }
    initialized = true;
    return poll_state ? 0 : -1;
}

bool SocketRecvDataPollOperation::abortNeedsClose() const {
    if (poll_state) {
        assert(dynamic_cast<SocketRecvPacketPollState*>(poll_state.get()));
        return reinterpret_cast<SocketRecvPacketPollState*>(poll_state.get())->mustCloseOnAbort();
    }
    return true;
}

SocketRecvPollOperation::SocketRecvPollOperation(ExceptionSink* xsink, ssize_t size, QoreSocketObject* sock, bool to_string)
        : SocketRecvPollOperationBase(sock, to_string), size(size) {
    init(xsink, false);
}

SocketRecvPollOperation::SocketRecvPollOperation(ExceptionSink* xsink, ssize_t size, QoreSocketObject* sock,
        bool to_string, bool defer_init) : SocketRecvPollOperationBase(sock, to_string), size(size) {
    init(xsink, defer_init);
}

void SocketRecvPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initPollState(xsink);
}

int SocketRecvPollOperation::initPollState(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }
    if (initIntern(xsink)) {
        return -1;
    }

    poll_state.reset(sock->priv->socket->startRecv(xsink, size));
    if (*xsink) {
        qore_socket_poll_claim::releaseLocked(this);
        return -1;
    }
    initialized = true;
    return poll_state ? 0 : -1;
}

bool SocketRecvPollOperation::abortNeedsClose() const {
    if (poll_state) {
        assert(dynamic_cast<SocketRecvPollState*>(poll_state.get()));
        return reinterpret_cast<SocketRecvPollState*>(poll_state.get())->mustCloseOnAbort();
    }
    return true;
}

SocketRecvSomePollOperation::SocketRecvSomePollOperation(ExceptionSink* xsink, ssize_t size, QoreSocketObject* sock,
        bool to_string) : SocketRecvPollOperationBase(sock, to_string), size(size > 0 ? size : 0) {
    init(xsink, false);
}

SocketRecvSomePollOperation::SocketRecvSomePollOperation(ExceptionSink* xsink, ssize_t size, QoreSocketObject* sock,
        bool to_string, bool defer_init) : SocketRecvPollOperationBase(sock, to_string), size(size > 0 ? size : 0) {
    init(xsink, defer_init);
}

void SocketRecvSomePollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initPollState(xsink);
}

int SocketRecvSomePollOperation::initPollState(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }
    if (initIntern(xsink)) {
        return -1;
    }

    poll_state.reset(sock->priv->socket->startRecvSome(xsink, this->size));
    if (*xsink) {
        qore_socket_poll_claim::releaseLocked(this);
        return -1;
    }
    initialized = true;
    return poll_state ? 0 : -1;
}

bool SocketRecvSomePollOperation::abortNeedsClose() const {
    if (poll_state) {
        assert(dynamic_cast<SocketRecvSomePollState*>(poll_state.get()));
        return reinterpret_cast<SocketRecvSomePollState*>(poll_state.get())->mustCloseOnAbort();
    }
    return true;
}

SocketRecvUntilBytesPollOperation::SocketRecvUntilBytesPollOperation(ExceptionSink* xsink, const QoreStringNode* pattern,
        QoreSocketObject* sock, bool to_string) : SocketRecvPollOperationBase(sock, to_string),
        pattern(pattern->stringRefSelf()) {
    init(xsink, false);
}

SocketRecvUntilBytesPollOperation::SocketRecvUntilBytesPollOperation(ExceptionSink* xsink,
        const QoreStringNode* pattern, QoreSocketObject* sock, bool to_string, bool defer_init)
        : SocketRecvPollOperationBase(sock, to_string), pattern(pattern->stringRefSelf()) {
    init(xsink, defer_init);
}

void SocketRecvUntilBytesPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initPollState(xsink);
}

int SocketRecvUntilBytesPollOperation::initPollState(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }
    if (initIntern(xsink)) {
        return -1;
    }

    poll_state.reset(sock->priv->socket->startRecvUntilBytes(xsink, pattern->c_str(), pattern->size()));
    if (*xsink) {
        qore_socket_poll_claim::releaseLocked(this);
        return -1;
    }
    initialized = true;
    return poll_state ? 0 : -1;
}

SocketRecvHttpLinePollOperation::SocketRecvHttpLinePollOperation(ExceptionSink* xsink, const QoreStringNode* pattern,
        QoreSocketObject* sock, bool to_string, bool defer_init, const char* what, size_t used, size_t message_max)
        : SocketRecvUntilBytesPollOperation(xsink, pattern, sock, to_string, defer_init),
        http_pattern(pattern->stringRefSelf()), what(what), used(used), message_max(message_max) {
    if (*xsink || defer_init) {
        // a deferred operation creates its poll state, with the limit, when the controller runs it
        return;
    }
    // the base class created the poll state, without the limit
    AutoLocker al(this->sock->priv->m);
    if (poll_state && applyLimit(xsink)) {
        poll_state.reset();
        qore_socket_poll_claim::releaseLocked(this);
    }
}

int SocketRecvHttpLinePollOperation::applyLimit(ExceptionSink* xsink) {
    if (message_max) {
        assert(dynamic_cast<SocketRecvUntilBytesPollState*>(poll_state.get()));
        static_cast<SocketRecvUntilBytesPollState*>(poll_state.get())->setMessageLimit(message_max);
        return 0;
    }
    return qore_socket_private::limitHttpRead(xsink, poll_state.get(), sock->priv->socket->getMaxHeaderSize(), used,
        what);
}

int SocketRecvHttpLinePollOperation::initPollState(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }
    if (initIntern(xsink)) {
        return -1;
    }

    poll_state.reset(sock->priv->socket->startRecvUntilBytes(xsink, http_pattern->c_str(), http_pattern->size()));
    if (!*xsink && poll_state && applyLimit(xsink)) {
        poll_state.reset();
    }
    if (*xsink) {
        qore_socket_poll_claim::releaseLocked(this);
        return -1;
    }
    initialized = true;
    return poll_state ? 0 : -1;
}

bool SocketRecvUntilBytesPollOperation::abortNeedsClose() const {
    if (poll_state) {
        assert(dynamic_cast<SocketRecvUntilBytesPollState*>(poll_state.get()));
        return reinterpret_cast<SocketRecvUntilBytesPollState*>(poll_state.get())->mustCloseOnAbort();
    }
    return true;
}

SocketReadHttpHeaderPollOperation::SocketReadHttpHeaderPollOperation(ExceptionSink* xsink, QoreSocketObject* sock)
        : SocketRecvPollOperationBase(sock, true), out(xsink) {
    init(xsink, false);
}

SocketReadHttpHeaderPollOperation::SocketReadHttpHeaderPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        bool defer_init) : SocketRecvPollOperationBase(sock, true), out(xsink) {
    init(xsink, defer_init);
}

void SocketReadHttpHeaderPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initPollState(xsink);
}

int SocketReadHttpHeaderPollOperation::initPollState(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }
    // the rest of a chunked body that was not read to its end would be taken for the header (issue 7417)
    if (sock->priv->socket->priv->checkHttpChunkedBodyFinished(xsink)) {
        return -1;
    }
    if (initIntern(xsink)) {
        return -1;
    }

    poll_state.reset(sock->priv->socket->startRecvUntilBytes(xsink, "\r\n\r\n", 4));
    if (!*xsink && poll_state
        && qore_socket_private::limitHttpRead(xsink, poll_state.get(), sock->priv->socket->getMaxHeaderSize(), 0,
            "header")) {
        poll_state.reset();
    }
    if (*xsink) {
        qore_socket_poll_claim::releaseLocked(this);
        return -1;
    }
    initialized = true;
    return poll_state ? 0 : -1;
}

QoreHashNode* SocketReadHttpHeaderPollOperation::continuePoll(ExceptionSink* xsink) {
    QoreHashNode* rv = SocketRecvPollOperationBase::continuePoll(xsink);
    // a draining server closes a connection that has not sent a byte of a request (one that waited for its request
    // when the drain started): the operation ends without a header, as when the peer closes it; a request that has
    // started to arrive is read and answered (qore#5899).  The state is read and released under the socket's lock,
    // as an abort can reset it from another thread
    if (rv && sock->priv->http_draining.load(std::memory_order_acquire) > 1) {
        bool ended = false;
        {
            AutoLocker al(sock->priv->m);
            if (poll_state
                    && !static_cast<SocketRecvUntilBytesPollState*>(poll_state.get())->getBytesReceived()) {
                poll_state.reset();
                qore_socket_poll_claim::releaseLocked(this);
                ended = true;
            }
        }
        if (ended) {
            // released outside the lock: the hash refers to the socket
            rv->deref(xsink);
            return nullptr;
        }
    }
    if (rv || !data) {
        return rv;
    }

    ReferenceHolder<QoreHashNode> info(new QoreHashNode(autoTypeInfo), xsink);
    assert(data->getType() == NT_STRING);
    // note: safe; the header data read from the socket is a string node made here
    SimpleRefHolder<QoreStringNode> hdrstr(reinterpret_cast<QoreStringNode*>(data.release()));
    // the header of a response read by an HTTP client must start with a valid status line, whatever it starts with
    // (qore#7485); the subclass that reads it is its mark, as the layout of this public class cannot change
    bool expect_response = dynamic_cast<const SocketReadHttpResponseHeaderPollOperation*>(this) != nullptr;
    ReferenceHolder<QoreHashNode> hdr(sock->priv->socket->priv->processHttpHeaderString(xsink, hdrstr, *info,
        QORE_SOURCE_SOCKET, "headers-raw", expect_response), xsink);
    if (*xsink) {
        return nullptr;
    }
    // Store result in member variable for getOutput() - don't return it from continuePoll()
    out = new QoreHashNode(autoTypeInfo);
    out->setKeyValue("hdr", hdr.release(), xsink);
    out->setKeyValue("info", info.release(), xsink);
    // Return nullptr to indicate operation is complete; result is available via getOutput()
    return nullptr;
}

QoreValue SocketReadHttpHeaderPollOperation::getOutput() const {
    AutoLocker al(sock->priv->m);
    return out.release();
}

bool SocketReadHttpHeaderPollOperation::abortNeedsClose() const {
    if (poll_state) {
        assert(dynamic_cast<SocketRecvUntilBytesPollState*>(poll_state.get()));
        return reinterpret_cast<SocketRecvUntilBytesPollState*>(poll_state.get())->mustCloseOnAbort();
    }
    return true;
}

SocketReadServerSentEventPollOperation::SocketReadServerSentEventPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock) : SocketRecvPollOperationBase(sock, false), event_data(QCS_UTF8), out(xsink) {
    init(xsink, false);
}

SocketReadServerSentEventPollOperation::SocketReadServerSentEventPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock, bool defer_init) : SocketRecvPollOperationBase(sock, false), event_data(QCS_UTF8),
        out(xsink) {
    init(xsink, defer_init);
}

SocketReadServerSentEventPollOperation::SocketReadServerSentEventPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock, const QoreStringNode* content_encoding, bool defer_init)
        : SocketReadServerSentEventPollOperation(xsink, sock, content_encoding, 0, defer_init) {
}

SocketReadServerSentEventPollOperation::SocketReadServerSentEventPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock, const QoreStringNode* content_encoding, int64 max_event_size, bool defer_init)
        : SocketRecvPollOperationBase(sock, false), event_data(QCS_UTF8), out(xsink),
        max_event_size(max_event_size) {
    if (const char* alg = CompressionTransforms::getContentCodingAlgorithm(content_encoding
            ? content_encoding->c_str() : nullptr)) {
        decode_alg = alg;
    }
    init(xsink, defer_init);
}

void SocketReadServerSentEventPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);
    initPollState(xsink);
}

int SocketReadServerSentEventPollOperation::initPollState(ExceptionSink* xsink) {
    assert(my_socket_priv::getPriv(*sock)->m.trylock());
    if (initialized) {
        return 0;
    }
    // the decoder is kept on the socket, as decompressed data can remain after the event is read
    qore_socket_private* sp = qore_socket_private::get(*my_socket_priv::getPriv(*sock)->socket);
    if (sp->setupSseDecoder(decode_alg.empty() ? nullptr : decode_alg.c_str(), xsink)) {
        return -1;
    }
    decoder = sp->sse_decoder.get();
    if (initIntern(xsink)) {
        return -1;
    }

    initialized = true;
    return 0;
}

bool SocketReadServerSentEventPollOperation::processSseChar(ExceptionSink* xsink, qore_socket_private* sp,
        char c) {
    if (!qore_socket_exec_process_sse_char(sp, event_data, eol_count, c)) {
        if (qore_socket_check_sse_event_size(event_data, max_event_size, xsink)) {
            qore_socket_poll_claim::releaseLocked(this);
            return true;
        }
        return false;
    }

    ReferenceHolder<QoreHashNode> parsed(QoreSocket::parseServerSentEvent(xsink, event_data), xsink);
    if (!*xsink && parsed && parsed->empty()) {
        // a block without a field is not an event, as no field of it was kept: the next event is read
        event_data.clear();
        eol_count = 0;
        return false;
    }
    qore_socket_poll_claim::releaseLocked(this);
    if (*xsink) {
        return true;
    }
    out = parsed.release();
    received = true;
    return true;
}

QoreHashNode* SocketReadServerSentEventPollOperation::continuePoll(ExceptionSink* xsink) {
    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);

    if (received) {
        return nullptr;
    }

    if (!initialized) {
        if (initPollState(xsink)) {
            return nullptr;
        }
    } else if (priv->checkOpen(xsink)) {
        return nullptr;
    }

    qore_socket_private* sp = qore_socket_private::get(*priv->socket);
    while (true) {
        if (decoder) {
            // decompressed data, including any left from the previous event, is processed before reading more
            int c = decoder->next(xsink);
            if (c == -2) {
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;
            }
            if (c >= 0) {
                if (processSseChar(xsink, sp, static_cast<char>(c))) {
                    return nullptr;
                }
                continue;
            }
        }

        if (!poll_state) {
            poll_state.reset(decoder
                ? priv->socket->startRecvSome(xsink, DEFAULT_SOCKET_BUFSIZE)
                : priv->socket->startRecv(xsink, 1));
            if (*xsink || !poll_state) {
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;
            }
        }

        int rc = poll_state->continuePoll(xsink);
        if (*xsink) {
            poll_state.reset();
            qore_socket_poll_claim::releaseLocked(this);
            return nullptr;
        }
        if (rc) {
            return getSocketPollInfoHash(xsink, rc);
        }

        SimpleRefHolder<BinaryNode> data(poll_state->takeOutput().get<BinaryNode>());
        poll_state.reset();
        if (!data || !data->size()) {
            qore_socket_poll_claim::releaseLocked(this);
            se_closed("Socket", "readServerSentEvent", xsink);
            return nullptr;
        }

        bytes_consumed = true;
        if (decoder) {
            decoder->feed(data->getPtr(), data->size());
            continue;
        }

        char c = *static_cast<const char*>(data->getPtr());
        if (processSseChar(xsink, sp, c)) {
            return nullptr;
        }
    }
}

QoreValue SocketReadServerSentEventPollOperation::getOutput() const {
    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);
    return out.release();
}

void SocketReadServerSentEventPollOperation::abort(ExceptionSink* xsink) {
    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);
    // Clear output under priv->m so we don't race continuePoll(), which
    // writes `out` while holding the lock.
    out = nullptr;
    SocketRecvPollOperationBase::abortLocked(xsink);
}

const char* SocketReadServerSentEventPollOperation::getStateImpl() const {
    return received ? "received" : "reading-sse";
}

bool SocketReadServerSentEventPollOperation::abortNeedsClose() const {
    if (bytes_consumed) {
        return true;
    }
    if (poll_state) {
        if (decoder) {
            assert(dynamic_cast<SocketRecvSomePollState*>(poll_state.get()));
            return reinterpret_cast<SocketRecvSomePollState*>(poll_state.get())->mustCloseOnAbort();
        } else {
            assert(dynamic_cast<SocketRecvPollState*>(poll_state.get()));
            return reinterpret_cast<SocketRecvPollState*>(poll_state.get())->mustCloseOnAbort();
        }
    }
    return true;
}

SocketReadHttpChunkedBodyPollOperation::SocketReadHttpChunkedBodyPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock, bool binary_body, bool read_once, int source)
        : SocketRecvPollOperationBase(sock, false), out(xsink),
          body_bin(binary_body ? new BinaryNode : nullptr),
          body_str(binary_body ? nullptr : new QoreStringNode(sock->getEncoding())),
          trailers(sock->getEncoding()), binary_body(binary_body), read_once(read_once), source(source),
          authorized_tid(q_gettid()) {
    assert(!read_once || binary_body);
}

void SocketReadHttpChunkedBodyPollOperation::cleanup(ExceptionSink* xsink) {
    out = nullptr;
    body_bin.discard();
    body_str.discard();
    data.discard();
    qore_socket_poll_claim::release(this);
    poll_state.reset();
    if (sock) {
        sock->deref(xsink);
        sock = nullptr;
    }
}

void SocketReadHttpChunkedBodyPollOperation::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        cleanup(xsink);
        delete this;
    }
}

void SocketReadHttpChunkedBodyPollOperation::startCurrentOp(ExceptionSink* xsink) {
    assert(!poll_state);

    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);
    if (priv->checkOpen(xsink)) {
        return;
    }
    if (priv->setNonBlockFromAsyncController(xsink, NB_RECV, authorized_tid)) {
        return;
    }
    set_non_block = true;
    switch (chunked_body_state) {
        case ChunkedBodyState::RECV_CHUNK_SIZE:
        case ChunkedBodyState::RECV_TRAILER: {
            current_read_to_string = true;
            poll_state.reset(priv->socket->startRecvUntilBytes(xsink, "\r\n", 2));
            if (!*xsink && poll_state) {
                // the lines of the trailer section count together against the limit (qore#6867)
                bool trailer = chunked_body_state == ChunkedBodyState::RECV_TRAILER;
                if (qore_socket_private::limitHttpRead(xsink, poll_state.get(), priv->socket->getMaxHeaderSize(),
                        trailer ? trailers.size() : 0, trailer ? "chunked body trailer" : "chunk size line")) {
                    poll_state.reset();
                }
            }
            break;
        }
        case ChunkedBodyState::RECV_CHUNK_DATA:
            current_read_to_string = false;
            poll_state.reset(priv->socket->startRecv(xsink, static_cast<size_t>(current_chunk_size + 2)));
            break;
        case ChunkedBodyState::DONE:
            qore_socket_poll_claim::releaseLocked(this);
            return;
    }

    if (*xsink || !poll_state) {
        qore_socket_poll_claim::releaseLocked(this);
    }
}

int SocketReadHttpChunkedBodyPollOperation::setOutputBody(ExceptionSink* xsink) {
    out = new QoreHashNode(autoTypeInfo);
    if (binary_body) {
        out->setKeyValue("body", body_bin.release(), xsink);
    } else {
        out->setKeyValue("body", body_str.release(), xsink);
    }
    return *xsink ? -1 : 0;
}

int SocketReadHttpChunkedBodyPollOperation::handleChunkSize(ExceptionSink* xsink) {
    ValueHolder line_val(data ? data->refSelf() : QoreValue(), xsink);
    data.discard();
    if (*xsink) {
        return -1;
    }
    if (line_val->getType() != NT_STRING) {
        xsink->raiseException("READ-HTTP-CHUNK-ERROR",
            "expected string output from async chunk-size read operation, got '%s'", line_val->getFullTypeName());
        return -1;
    }

    // note: the value can be held in inline short string storage, which has no QoreStringNode, so
    // the data helper must be used to read the bytes
    QoreStringDataHelper line(*line_val);
    const char* line_str = line.c_str();
    // the line is taken as every reader of a chunked body takes it (issue 7417)
    size_t line_len = qore_socket_private::httpLinePayloadSize(line_str, line.size());

    int64_t chunk_size = 0;
    if (qore_socket_exec_parse_http_chunk_size(line_str, line_len, chunk_size, xsink)) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    priv->doChunkedReadEvent(QORE_EVENT_HTTP_CHUNK_SIZE, static_cast<size_t>(chunk_size), line_len, source);
    bytes_consumed = true;

    if (!chunk_size) {
        if (setOutputBody(xsink)) {
            return -1;
        }
        chunked_body_state = ChunkedBodyState::RECV_TRAILER;
        return 0;
    }

    // the limit is applied before the chunk is read, so that no memory is allocated for data over it (issue 7417)
    int64 body_size = binary_body ? static_cast<int64>(body_bin->size()) : static_cast<int64>(body_str->size());
    int64 max_chunked_body_size = priv->getMaxChunkedBodySize();
    if (max_chunked_body_size > 0 && chunk_size > max_chunked_body_size - body_size) {
        xsink->raiseException("HTTP-BODY-TOO-LARGE", "chunked body size " QLLD " exceeds maximum " QLLD,
            body_size + static_cast<int64>(chunk_size), max_chunked_body_size);
        return -1;
    }

    current_chunk_size = chunk_size;
    chunked_body_state = ChunkedBodyState::RECV_CHUNK_DATA;
    return 0;
}

int SocketReadHttpChunkedBodyPollOperation::handleChunkData(ExceptionSink* xsink) {
    ValueHolder data_val(data ? data->refSelf() : QoreValue(), xsink);
    data.discard();
    if (*xsink) {
        return -1;
    }
    if (data_val->getType() != NT_BINARY) {
        xsink->raiseException("READ-HTTP-CHUNK-ERROR",
            "expected binary output from async chunk data read operation, got '%s'", data_val->getFullTypeName());
        return -1;
    }

    const BinaryNode* bin = data_val->get<const BinaryNode>();
    size_t chunk_size = static_cast<size_t>(current_chunk_size);
    if (bin->size() < chunk_size + 2) {
        xsink->raiseException("READ-HTTP-CHUNK-ERROR", "read " QLLD " bytes for HTTP chunk size " QLLD,
            (int64)(bin->size()), (int64)chunk_size);
        return -1;
    }
    // the chunk data ends with a line end (RFC 9112 section 7.1)
    if (memcmp(static_cast<const char*>(bin->getPtr()) + chunk_size, "\r\n", 2)) {
        xsink->raiseException("READ-HTTP-CHUNK-ERROR", "the data of a chunk of " QLLD " bytes is not followed by "
            "a line end", (int64)chunk_size);
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    priv->doDataEvent(QORE_EVENT_HTTP_CHUNKED_DATA_READ, source, bin->getPtr(), chunk_size);
    bytes_consumed = true;
    if (qore_socket_append_http_body(xsink, binary_body ? *body_bin : nullptr, binary_body ? nullptr : *body_str,
            bin->getPtr(), chunk_size)) {
        return -1;
    }

    int64 body_size = binary_body ? static_cast<int64>(body_bin->size()) : static_cast<int64>(body_str->size());
    int64 max_chunked_body_size = priv->getMaxChunkedBodySize();
    if (max_chunked_body_size > 0 && body_size > max_chunked_body_size) {
        xsink->raiseException("HTTP-BODY-TOO-LARGE", "chunked body size " QLLD " exceeds maximum " QLLD,
            body_size, max_chunked_body_size);
        return -1;
    }

    priv->doChunkedReadEvent(QORE_EVENT_HTTP_CHUNKED_DATA_RECEIVED, chunk_size, chunk_size + 2, source);
    if (read_once) {
        if (setOutputBody(xsink)) {
            return -1;
        }
        chunked_body_state = ChunkedBodyState::DONE;
        received = true;
        return 0;
    }

    current_chunk_size = 0;
    chunked_body_state = ChunkedBodyState::RECV_CHUNK_SIZE;
    return 0;
}

int SocketReadHttpChunkedBodyPollOperation::handleTrailer(ExceptionSink* xsink) {
    ValueHolder line_val(data ? data->refSelf() : QoreValue(), xsink);
    data.discard();
    if (*xsink) {
        return -1;
    }
    if (line_val->getType() != NT_STRING) {
        xsink->raiseException("READ-HTTP-CHUNK-ERROR",
            "expected string output from async chunk trailer read operation, got '%s'",
            line_val->getFullTypeName());
        return -1;
    }

    // note: a blank line is always held in inline short string storage, which has no
    // QoreStringNode, so the data helper must be used to compare it
    QoreStringDataHelper line(*line_val);
    bytes_consumed = true;
    if (line == "\r\n") {
        if (!trailers.empty()) {
            my_socket_priv* priv = my_socket_priv::getPriv(*sock);
            // the result holds the body: the trailer fields are given under "trailers" (qore#6761)
            if (priv->convertHeaderToHash(**out, trailers, xsink, nullptr, true)) {
                return -1;
            }
            priv->doReadHttpHeaderEvent(QORE_EVENT_HTTP_FOOTERS_RECEIVED, **out, source);
        }
        // the whole body has been read
        my_socket_priv::getPriv(*sock)->finishHttpChunkedBodyRead();
        chunked_body_state = ChunkedBodyState::DONE;
        received = true;
        return 0;
    }

    trailers.concat(line.c_str(), line.size());
    return 0;
}

QoreHashNode* SocketReadHttpChunkedBodyPollOperation::continuePoll(ExceptionSink* xsink) {
    if (received) {
        return nullptr;
    }

    if (!http_expect_cleared) {
        // the body is unfinished until the read reaches its end (issue 7417)
        my_socket_priv::getPriv(*sock)->startHttpChunkedBodyRead();
        http_expect_cleared = true;
    }

    unsigned cancel_check = 0;
    while (!received) {
        if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "socket chunked body read")) {
            chunked_body_state = ChunkedBodyState::DONE;
            return nullptr;
        }

        if (!poll_state) {
            startCurrentOp(xsink);
            if (*xsink) {
                chunked_body_state = ChunkedBodyState::DONE;
                return nullptr;
            }
            if (!poll_state) {
                chunked_body_state = ChunkedBodyState::DONE;
                received = true;
                return nullptr;
            }
        }

        int poll_rc = 0;
        {
            my_socket_priv* priv = my_socket_priv::getPriv(*sock);
            AutoLocker al(priv->m);

            if (priv->checkOpen(xsink)) {
                chunked_body_state = ChunkedBodyState::DONE;
                return nullptr;
            }

            poll_rc = poll_state->continuePoll(xsink);
            if (*xsink) {
                poll_state.reset();
                qore_socket_poll_claim::releaseLocked(this);
                chunked_body_state = ChunkedBodyState::DONE;
                return nullptr;
            }
            if (!poll_rc) {
                SimpleRefHolder<BinaryNode> d(poll_state->takeOutput().get<BinaryNode>());
                bool ok = true;
                if (current_read_to_string) {
                    size_t len = d->size();
                    char* buf = reinterpret_cast<char*>(d->giveBuffer());
                    char* nbuf = reinterpret_cast<char*>(q_realloc(buf, len + 1));
                    if (!nbuf) {
                        xsink->outOfMemory();
                        ok = false;
                    } else {
                        nbuf[len] = '\0';
                        data = new QoreStringNode(nbuf, len, len + 1, sock->getEncoding());
                    }
                } else {
                    data = d.release();
                }
                poll_state.reset();
                qore_socket_poll_claim::releaseLocked(this);
                if (!ok) {
                    chunked_body_state = ChunkedBodyState::DONE;
                    return nullptr;
                }
            }
        }

        if (poll_rc) {
            return getSocketPollInfoHash(xsink, poll_rc);
        }

        int rc = 0;
        switch (chunked_body_state) {
            case ChunkedBodyState::RECV_CHUNK_SIZE:
                rc = handleChunkSize(xsink);
                break;
            case ChunkedBodyState::RECV_CHUNK_DATA:
                rc = handleChunkData(xsink);
                break;
            case ChunkedBodyState::RECV_TRAILER:
                rc = handleTrailer(xsink);
                break;
            case ChunkedBodyState::DONE:
                received = true;
                return nullptr;
        }
        if (rc || *xsink) {
            chunked_body_state = ChunkedBodyState::DONE;
            return nullptr;
        }
    }

    return nullptr;
}

void SocketReadHttpChunkedBodyPollOperation::abort(ExceptionSink* xsink) {
    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);
    // All shared-state mutation must happen under priv->m: continuePoll()
    // touches every one of these fields while holding the lock, so
    // unsynchronized clears would race with in-flight I/O on the
    // controller thread.
    //
    // abortNeedsClose() must be evaluated BEFORE poll_state.reset(): for
    // this class it inspects poll_state->getBytesReceived() to decide
    // whether a partially-read chunk leaves the connection unusable.
    // Resetting poll_state first would lose that signal and risk
    // returning a desynced connection to the pool.
    bool needs_close = abortNeedsClose();
    poll_state.reset();
    qore_socket_poll_claim::releaseLocked(this);
    if (needs_close) {
        qore_socket_close_from_controller(priv->socket);
    }
    out = nullptr;
    data.discard();
    chunked_body_state = ChunkedBodyState::DONE;
    received = true;
}

QoreValue SocketReadHttpChunkedBodyPollOperation::getOutput() const {
    return out.release();
}

const char* SocketReadHttpChunkedBodyPollOperation::getStateImpl() const {
    switch (chunked_body_state) {
        case ChunkedBodyState::RECV_CHUNK_SIZE:
            return "recv-chunk-size";
        case ChunkedBodyState::RECV_CHUNK_DATA:
            return "recv-chunk-data";
        case ChunkedBodyState::RECV_TRAILER:
            return "recv-chunk-trailer";
        case ChunkedBodyState::DONE:
            return "received";
        default:
            return "unknown";
    }
}

bool SocketReadHttpChunkedBodyPollOperation::goalReached() const {
    return received;
}

bool SocketReadHttpChunkedBodyPollOperation::abortNeedsClose() const {
    if (bytes_consumed) {
        return true;
    }
    if (!poll_state) {
        return false;
    }
    if (current_read_to_string) {
        assert(dynamic_cast<SocketRecvUntilBytesPollState*>(poll_state.get()));
        return reinterpret_cast<SocketRecvUntilBytesPollState*>(poll_state.get())->mustCloseOnAbort();
    }
    assert(dynamic_cast<SocketRecvPollState*>(poll_state.get()));
    return reinterpret_cast<SocketRecvPollState*>(poll_state.get())->mustCloseOnAbort();
}

// SocketReadHttpBodyPollOperation implementation

SocketReadHttpBodyPollOperation::SocketReadHttpBodyPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock, int status_code, int64_t content_length,
        bool chunked, bool connection_close, bool is_head)
        : SocketPollOperationBase(nullptr), sock_obj(sock), body_state(BodyState::DONE) {
    // sock is ref'd by caller

    // Determine if body exists
    bool no_body = is_head
        || (status_code >= 100 && status_code < 200)
        || status_code == 204
        || status_code == 304;

    if (no_body || (content_length == 0 && !chunked && !connection_close)) {
        return;
    }

    body = new BinaryNode();

    if (chunked) {
        // the body is unfinished until the read reaches its end (issue 7417)
        my_socket_priv::getPriv(*sock_obj)->startHttpChunkedBodyRead();
        body_state = BodyState::RECV_CHUNK_SIZE;
        startBodyRead(xsink);
    } else if (content_length > 0) {
        body_state = BodyState::RECV_LENGTH;
        remaining = content_length;
        startBodyRead(xsink);
    } else if (connection_close) {
        body_state = BodyState::RECV_CLOSE;
        startBodyRead(xsink);
    }
    // else: no Content-Length, not chunked, not connection-close = no body (already DONE)
}

SocketReadHttpBodyPollOperation::~SocketReadHttpBodyPollOperation() {
    // cleanup() should have been called via deref()
}

void SocketReadHttpBodyPollOperation::cleanup(ExceptionSink* xsink) {
    if (current_op) {
        current_op->deref(xsink);
        current_op = nullptr;
    }
    if (body) {
        body->deref(xsink);
        body = nullptr;
    }
    if (sock_obj) {
        sock_obj->deref(xsink);
        sock_obj = nullptr;
    }
}

void SocketReadHttpBodyPollOperation::releaseCurrentOp(ExceptionSink* xsink) {
    if (current_op) {
        current_op->deref(xsink);
        current_op = nullptr;
    }
}

void SocketReadHttpBodyPollOperation::startBodyRead(ExceptionSink* xsink) {
    sock_obj->ref();
    switch (body_state) {
        case BodyState::RECV_LENGTH:
            current_op = new SocketRecvPollOperation(xsink, (ssize_t)remaining, sock_obj, false);
            break;
        case BodyState::RECV_CHUNK_SIZE: {
            SimpleRefHolder<QoreStringNode> pattern(new QoreStringNode("\r\n"));
            current_op = new SocketRecvHttpLinePollOperation(xsink, *pattern, sock_obj, true, false,
                "chunk size line");
            break;
        }
        case BodyState::RECV_CLOSE:
            current_op = new SocketRecvDataPollOperation(xsink, sock_obj, false);
            break;
        default:
            sock_obj->deref(xsink);
            break;
    }
    if (*xsink && current_op) {
        current_op->deref(xsink);
        current_op = nullptr;
    }
    // Share parent's QoreObject self with inner op so getSocketPollInfoHash()
    // can access the "sock" member for SocketPollInfo creation.
    // Inner ops are raw C++ objects (not wrapped in their own QoreObject),
    // so they need the parent's self to produce valid poll info.
    if (current_op && self) {
        current_op->setSelf(*self);
    }
}

QoreHashNode* SocketReadHttpBodyPollOperation::continuePoll(ExceptionSink* xsink) {
    // Ensure current inner op has self set for getSocketPollInfoHash().
    // Inner ops created in the constructor don't have self yet (it's set after
    // construction via setSelf()), so propagate it on first continuePoll() call.
    if (current_op && self && !current_op->self) {
        current_op->setSelf(*self);
    }
    if (body_state == BodyState::DONE) {
        return nullptr;
    }

    while (true) {
        if (!current_op) {
            body_state = BodyState::DONE;
            return nullptr;
        }

        ExceptionSink poll_xsink;
        QoreHashNode* poll_info = current_op->continuePoll(&poll_xsink);
        if (poll_xsink) {
            if (body_state == BodyState::RECV_CLOSE) {
                // Read error in connection-close mode means EOF — body is complete
                poll_xsink.clear();
                body_state = BodyState::DONE;
                return nullptr;
            }
            xsink->assimilate(poll_xsink);
            body_state = BodyState::DONE;
            return nullptr;
        }

        if (poll_info) {
            return poll_info;
        }

        if (!current_op->goalReached()) {
            // the data ended before the end of a chunked body: it is not taken for the complete body (issue 7417)
            if (body_state == BodyState::RECV_CHUNK_SIZE || body_state == BodyState::RECV_CHUNK_DATA
                || body_state == BodyState::RECV_CHUNK_CRLF) {
                xsink->raiseException("READ-HTTP-CHUNK-ERROR", "the data ended before the end of the chunked body");
            }
            body_state = BodyState::DONE;
            return nullptr;
        }

        switch (body_state) {
            case BodyState::RECV_LENGTH:
                return handleRecvLength(xsink);
            case BodyState::RECV_CHUNK_SIZE:
                return handleRecvChunkSize(xsink);
            case BodyState::RECV_CHUNK_DATA:
                return handleRecvChunkData(xsink);
            case BodyState::RECV_CHUNK_CRLF:
                return handleRecvChunkCrlf(xsink);
            case BodyState::RECV_CLOSE:
                return handleRecvClose(xsink);
            default:
                return nullptr;
        }
    }
}

QoreHashNode* SocketReadHttpBodyPollOperation::handleRecvLength(ExceptionSink* xsink) {
    ValueHolder data(current_op->getOutput(), xsink);
    releaseCurrentOp(xsink);

    if (data->getType() == NT_BINARY) {
        const BinaryNode* bin = data->get<const BinaryNode>();
        if (bin->size() > 0) {
            // an exception is raised if the memory cannot be allocated (issue 7417)
            qore_socket_append_http_body(xsink, body, nullptr, bin->getPtr(), bin->size());
        }
    }

    body_state = BodyState::DONE;
    return nullptr;
}

QoreHashNode* SocketReadHttpBodyPollOperation::handleRecvChunkSize(ExceptionSink* xsink) {
    ValueHolder line_val(current_op->getOutput(), xsink);
    releaseCurrentOp(xsink);

    if (line_val->getType() != NT_STRING) {
        // the data ended or was not read: the body is not complete (issue 7417)
        xsink->raiseException("READ-HTTP-CHUNK-ERROR", "expected a chunk size line, got '%s'",
            line_val->getFullTypeName());
        body_state = BodyState::DONE;
        return nullptr;
    }

    QoreStringValueHelper line(*line_val);
    // the size is parsed as the other readers of a chunked body parse it (issue 7417)
    int64_t chunk_size = 0;
    if (qore_socket_private::parseHttpChunkSize(line->c_str(),
            qore_socket_private::httpLinePayloadSize(line->c_str(), line->size()), chunk_size, xsink)) {
        body_state = BodyState::DONE;
        return nullptr;
    }

    printd(5, "SocketReadHttpBodyPollOperation::handleRecvChunkSize() chunk_size=%lld\n",
        (long long)chunk_size);

    if (chunk_size == 0) {
        // Last chunk — read trailing CRLF (or trailers followed by CRLF)
        body_state = BodyState::RECV_CHUNK_CRLF;
        // in a chunked body, which does not use the Content-Length counter, this counts the bytes of the trailer
        // section read, for the size limit (qore#6867)
        remaining = 0;
        sock_obj->ref();
        SimpleRefHolder<QoreStringNode> pattern(new QoreStringNode("\r\n"));
        current_op = new SocketRecvHttpLinePollOperation(xsink, *pattern, sock_obj, true, false,
            "chunked body trailer");
        if (*xsink) {
            releaseCurrentOp(xsink);
            body_state = BodyState::DONE;
            return nullptr;
        }
        return continuePoll(xsink);
    }

    // the limit of the socket is applied before the chunk is read, so that no memory is allocated for data over it
    // (issue 7417)
    int64 max_chunked_body_size = my_socket_priv::getPriv(*sock_obj)->getMaxChunkedBodySize();
    if (max_chunked_body_size > 0 && chunk_size > max_chunked_body_size - static_cast<int64>(body->size())) {
        xsink->raiseException("HTTP-BODY-TOO-LARGE", "chunked body size " QLLD " exceeds maximum " QLLD,
            static_cast<int64>(body->size()) + static_cast<int64>(chunk_size), max_chunked_body_size);
        body_state = BodyState::DONE;
        return nullptr;
    }

    // Read chunk data + trailing CRLF (chunk_size + 2 bytes)
    body_state = BodyState::RECV_CHUNK_DATA;
    remaining = chunk_size;
    sock_obj->ref();
    current_op = new SocketRecvPollOperation(xsink, (ssize_t)(chunk_size + 2), sock_obj, false);
    if (*xsink) {
        releaseCurrentOp(xsink);
        body_state = BodyState::DONE;
        return nullptr;
    }
    return continuePoll(xsink);
}

QoreHashNode* SocketReadHttpBodyPollOperation::handleRecvChunkData(ExceptionSink* xsink) {
    ValueHolder data_val(current_op->getOutput(), xsink);
    releaseCurrentOp(xsink);

    // the chunk data, which ends with a line end (RFC 9112 section 7.1); data that ended before it, or a chunk not
    // followed by a line end, is refused, and the body is not complete (issue 7417)
    size_t chunk_size = static_cast<size_t>(remaining);
    const BinaryNode* bin = data_val->getType() == NT_BINARY ? data_val->get<const BinaryNode>() : nullptr;
    if (!bin || bin->size() != chunk_size + 2) {
        xsink->raiseException("READ-HTTP-CHUNK-ERROR", "read " QLLD " bytes for HTTP chunk size " QLLD,
            bin ? (int64)bin->size() : 0ll, (int64)chunk_size);
        body_state = BodyState::DONE;
        return nullptr;
    }
    if (memcmp(static_cast<const char*>(bin->getPtr()) + chunk_size, "\r\n", 2)) {
        xsink->raiseException("READ-HTTP-CHUNK-ERROR", "the data of a chunk of " QLLD " bytes is not followed by "
            "a line end", (int64)chunk_size);
        body_state = BodyState::DONE;
        return nullptr;
    }
    if (qore_socket_append_http_body(xsink, body, nullptr, bin->getPtr(), chunk_size)) {
        body_state = BodyState::DONE;
        return nullptr;
    }
    remaining = 0;

    // Read next chunk size
    body_state = BodyState::RECV_CHUNK_SIZE;
    sock_obj->ref();
    SimpleRefHolder<QoreStringNode> pattern(new QoreStringNode("\r\n"));
    current_op = new SocketRecvHttpLinePollOperation(xsink, *pattern, sock_obj, true, false,
        "chunk size line");
    if (*xsink) {
        releaseCurrentOp(xsink);
        body_state = BodyState::DONE;
        return nullptr;
    }
    return continuePoll(xsink);
}

QoreHashNode* SocketReadHttpBodyPollOperation::handleRecvChunkCrlf(ExceptionSink* xsink) {
    ValueHolder line_val(current_op->getOutput(), xsink);
    releaseCurrentOp(xsink);

    if (line_val->getType() == NT_STRING) {
        QoreStringValueHelper line(*line_val);
        if (line->size() == 2 && !strcmp(line->c_str(), "\r\n")) {
            // Empty line — chunked transfer complete; the whole body has been read
            my_socket_priv::getPriv(*sock_obj)->finishHttpChunkedBodyRead();
            body_state = BodyState::DONE;
            return nullptr;
        }
        // Trailer line — checked as the other readers of a chunked body check the trailer section, so that the
        // section ends where they end it: a field line, or an obsolete line folding after one, that ends with CRLF;
        // a bare LF line end or an empty line in the section is refused, as the text after it would be lost
        // (the fields are not given by this reader)
        if (!remaining || (*line->c_str() != ' ' && *line->c_str() != '\t')) {
            std::string text(line->c_str(), line->size());
            if (qore_socket_private::checkHttpFieldLines(xsink, &text[0], false, false, "READ-HTTP-CHUNK-ERROR",
                    "chunked body trailer", true, true)) {
                body_state = BodyState::DONE;
                return nullptr;
            }
        } else if (line->size() < 2 || memchr(line->c_str(), '\n', line->size() - 1)
                || memchr(line->c_str(), '\r', line->size() - 2)) {
            xsink->raiseException("READ-HTTP-CHUNK-ERROR", "invalid HTTP chunked body trailer received with a "
                "bare CR or LF character in an obsolete line folding");
            body_state = BodyState::DONE;
            return nullptr;
        }
        // read the next line; the lines of the section count together against the limit
        printd(5, "SocketReadHttpBodyPollOperation::handleRecvChunkCrlf() trailer line\n");
        remaining += static_cast<int64_t>(line->size());
        sock_obj->ref();
        SimpleRefHolder<QoreStringNode> pattern(new QoreStringNode("\r\n"));
        current_op = new SocketRecvHttpLinePollOperation(xsink, *pattern, sock_obj, true, false,
            "chunked body trailer", static_cast<size_t>(remaining));
        if (*xsink) {
            releaseCurrentOp(xsink);
            body_state = BodyState::DONE;
            return nullptr;
        }
        return continuePoll(xsink);
    }

    // the data ended or was not read: the body is not complete (issue 7417)
    xsink->raiseException("READ-HTTP-CHUNK-ERROR", "expected a chunked body trailer line, got '%s'",
        line_val->getFullTypeName());
    body_state = BodyState::DONE;
    return nullptr;
}

QoreHashNode* SocketReadHttpBodyPollOperation::handleRecvClose(ExceptionSink* xsink) {
    ValueHolder data_val(current_op->getOutput(), xsink);
    releaseCurrentOp(xsink);

    bool has_data = false;
    if (data_val->getType() == NT_BINARY) {
        const BinaryNode* bin = data_val->get<const BinaryNode>();
        if (bin->size() > 0) {
            has_data = true;
            if (qore_socket_append_http_body(xsink, body, nullptr, bin->getPtr(), bin->size())) {
                body_state = BodyState::DONE;
                return nullptr;
            }
        }
    }

    if (has_data) {
        // Read more data
        sock_obj->ref();
        current_op = new SocketRecvDataPollOperation(xsink, sock_obj, false);
        if (*xsink) {
            releaseCurrentOp(xsink);
            body_state = BodyState::DONE;
            return nullptr;
        }
        return continuePoll(xsink);
    }

    // Empty read = EOF — server closed connection
    body_state = BodyState::DONE;
    return nullptr;
}

void SocketReadHttpBodyPollOperation::abort(ExceptionSink* xsink) {
    if (current_op) {
        current_op->abort(xsink);
    }
    body_state = BodyState::DONE;
}

QoreValue SocketReadHttpBodyPollOperation::getOutput() const {
    if (body) {
        body->ref();
        return body;
    }
    return QoreValue();
}

const char* SocketReadHttpBodyPollOperation::getStateImpl() const {
    switch (body_state) {
        case BodyState::RECV_LENGTH: return "recv_body_length";
        case BodyState::RECV_CHUNK_SIZE: return "recv_chunk_size";
        case BodyState::RECV_CHUNK_DATA: return "recv_chunk_data";
        case BodyState::RECV_CHUNK_CRLF: return "recv_chunk_crlf";
        case BodyState::RECV_CLOSE: return "recv_body_close";
        case BodyState::DONE: return "done";
        default: return "unknown";
    }
}

bool SocketReadHttpBodyPollOperation::goalReached() const {
    return body_state == BodyState::DONE;
}

void SocketReadHttpBodyPollOperation::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        cleanup(xsink);
        delete this;
    }
}

// SocketSendAndReadHeaderPollOperation implementation

#ifdef DEBUG
//! the offset of the keep-alive idle clock from the monotonic clock in milliseconds (debug builds; qore#7855)
static std::atomic<int64> qore_dbg_http_idle_clock_offset_ms{0};

void qore_dbg_set_http_idle_clock_offset(int64 offset_ms) {
    qore_dbg_http_idle_clock_offset_ms.store(offset_ms);
}

namespace {
//! the idle times started after a response (debug builds; qore#7855)
struct QoreDbgHttpIdleEntries {
    QoreThreadLock lock;
    QoreCondition cond;
    int64 count = 0;

    static QoreDbgHttpIdleEntries& get() {
        // never destroyed: code run at exit can still use an HTTP connection (qore#8450)
        static QoreNeverDestroyed<QoreDbgHttpIdleEntries> state;
        return state.value;
    }
};
}

//! counts an idle time started after a response and wakes the threads waiting for it
static void qore_dbg_http_idle_entered() {
    QoreDbgHttpIdleEntries& state = QoreDbgHttpIdleEntries::get();
    AutoLocker al(state.lock);
    ++state.count;
    state.cond.broadcast();
}

int64 qore_dbg_http_idle_entries() {
    QoreDbgHttpIdleEntries& state = QoreDbgHttpIdleEntries::get();
    AutoLocker al(state.lock);
    return state.count;
}

bool qore_dbg_wait_http_idle_entries(int64 count, int64 timeout_ms) {
    QoreDbgHttpIdleEntries& state = QoreDbgHttpIdleEntries::get();
    // on the monotonic clock, which the idle clock offset does not move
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

int64 qore_http_idle_clock_ms() {
    // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
    int64 now_ms = q_get_monotonic_us() / 1000;
#ifdef DEBUG
    now_ms += qore_dbg_http_idle_clock_offset_ms.load();
#endif
    return now_ms;
}

//! Adds the time left to an idle deadline to the poll info of an operation that waits for the next request (qore#7488)
/** The event loop then wakes the operation when the deadline passes, so that a connection that stays idle is closed at
    its TTL, not only when a request comes or when the whole operation times out (as
    HttpKeepAlivePollOperationBase::continueIdlePoll() does).

    @param info the poll info, returned (nullptr with an exception)
    @param idle_deadline_ms the idle deadline on the monotonic clock in milliseconds; 0 for none
*/
static QoreHashNode* qore_add_idle_deadline_poll_timeout(QoreHashNode* info, int64 idle_deadline_ms,
        ExceptionSink* xsink) {
    if (info && idle_deadline_ms > 0) {
        // the idle phase closes the connection once the monotonic clock is past the deadline: the wake-up comes 1 ms
        // after it, so that the check at the wake-up sees it passed
        int64 left_ms = idle_deadline_ms - qore_http_idle_clock_ms() + 1;
        // a wake-up before the deadline polls again with the time then left: the controller takes an int
        if (left_ms > INT_MAX) {
            left_ms = INT_MAX;
        } else if (left_ms < 1) {
            left_ms = 1;
        }
        info->setKeyValue("poll_timeout_ms", left_ms, xsink);
    }
    return info;
}

SocketSendAndReadHeaderPollOperation::SocketSendAndReadHeaderPollOperation(ExceptionSink* xsink,
        BinaryNode* response_data, QoreSocketObject* sock, int64 idle_timeout_ms)
        : SocketPollSocketOperationBase(sock), send_data(response_data),
          buf(reinterpret_cast<const char*>(response_data->getPtr())),
          size(response_data->size()),
          idle_timeout_ms(idle_timeout_ms), header_output(nullptr) {
    {
        // the idle timeout is given as a deadline; a request answered by a fast route moves it on
        // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
        int64 now_ms = qore_http_idle_clock_ms();
        idle_ttl_ms = idle_timeout_ms > now_ms ? idle_timeout_ms - now_ms : 0;
    }
    AutoLocker al(sock->priv->m);

    // throw an exception and exit if the object is no longer open or valid
    if (sock->priv->checkOpen(xsink)) {
        return;
    }

    if (!sock->priv->setNonBlock(xsink)) {
        if (!size) {
            // nothing to send (the first request of a new connection): wait for it
            send_data.discard();
            phase = Phase::Idle;
            set_non_block = true;
            return;
        }
        poll_state.reset(sock->priv->socket->startSend(xsink, buf, size));
        if (!poll_state) {
            sock->priv->clearNonBlock();
        } else {
            set_non_block = true;
        }
    }
}

int64 SocketSendAndReadHeaderPollOperation::getResponseSendProgress(bool& waiting_for_socket) const {
    AutoLocker al(sock->priv->m);
    if (phase != Phase::Sending || !poll_state) {
        return -1;
    }
    waiting_for_socket = true;
    return std::max<int64>(0, static_cast<int64>(static_cast<SocketSendPollState*>(poll_state.get())->getBytesSent())
        - qore_socket_private::getUnacknowledgedBytes(qore_socket_private::get(*sock->priv->socket)->sock));
}

const char* SocketSendAndReadHeaderPollOperation::getStateImpl() const {
    switch (phase) {
        case Phase::Sending: return "sending";
        case Phase::Idle: return "idle";
        case Phase::ReadingHeader: return "reading-header";
        case Phase::Complete: return "header-complete";
        case Phase::Timeout: return "timeout";
        case Phase::Closed: return "closed";
        case Phase::Error: return "error";
        default: return "unknown";
    }
}

QoreHashNode* SocketSendAndReadHeaderPollOperation::continuePoll(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);
    if (sock->priv->checkOpen(xsink)) {
        printd(5, "SocketSendAndReadHeaderPollOperation::continuePoll() socket NOT open, phase=%d\n", (int)phase);
        phase = Phase::Error;
        return nullptr;
    }

    switch (phase) {
        case Phase::Sending: {
            if (!poll_state) {
                phase = Phase::Error;
                return nullptr;
            }
            // Drive the send poll state
            int rc = poll_state->continuePoll(xsink);
            if (*xsink) {
                phase = Phase::Error;
                poll_state.reset();
                return nullptr;
            }
            if (rc) {
                // Need more I/O for sending
                return getSocketPollInfoHash(xsink, rc);
            }
            // Send complete — free send data and poll state, transition to idle
            poll_state.reset();
            send_data.discard();
            fast_wire.reset();
            if (fast_close) {
                // the response of a fast route to a request that asked for the connection to be closed was sent: the
                // controller closes the connection when the operation completes in this phase
                phase = Phase::Closed;
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;
            }
            return enterIdle(xsink);
        }

        case Phase::Idle: {
            // Check idle timeout
            // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
            int64 now_ms = qore_http_idle_clock_ms();
            if (idle_timeout_ms > 0 && now_ms > idle_timeout_ms) {
                phase = Phase::Timeout;
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;
            }
            int idle_rc = qore_socket_object_private(sock).checkIdleDataForAsyncPollLocked(xsink, true);
            if (*xsink || idle_rc < 0) {
                phase = Phase::Closed;
                qore_socket_close_from_controller(sock->priv->socket);
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;
            }
            if (!idle_rc) {
                // a draining server closes a connection that has no request: one that has had a response, or any
                // that waited for a request when the drain started (level 2); the first request of a new connection
                // is served; a request that arrived is read and answered with Connection: close (qore#5899)
                int draining = sock->priv->http_draining.load(std::memory_order_acquire);
                if (draining > 1 || (draining && responded)) {
                    phase = Phase::Closed;
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }
                return qore_add_idle_deadline_poll_timeout(getSocketPollInfoHash(xsink, SOCK_POLLIN), idle_timeout_ms,
                    xsink);
            }
            // Data is available — transition to header reading; the rest of a chunked body that was not read to its
            // end would be taken for the header (issue 7417)
            if (!sock->priv->socket->priv->checkHttpChunkedBodyFinished(xsink)) {
                poll_state.reset(sock->priv->socket->startRecvUntilBytes(xsink, "\r\n\r\n", 4));
            }
            if (!*xsink && poll_state
                && qore_socket_private::limitHttpRead(xsink, poll_state.get(),
                    sock->priv->socket->getMaxHeaderSize(), 0, "header")) {
                poll_state.reset();
            }
            if (*xsink || !poll_state) {
                phase = Phase::Error;
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;
            }
            phase = Phase::ReadingHeader;
        }
        // fall through to drive header read immediately

        case Phase::ReadingHeader: {
            if (!poll_state) {
                phase = Phase::Error;
                return nullptr;
            }
            int rc = poll_state->continuePoll(xsink);
            if (*xsink) {
                phase = Phase::Error;
                poll_state.reset();
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;
            }
            if (rc) {
                // Need more I/O for header reading
                return getSocketPollInfoHash(xsink, rc);
            }
            // Header read complete — parse it
            SimpleRefHolder<BinaryNode> raw(poll_state->takeOutput().get<BinaryNode>());
            poll_state.reset();

            // a route of the listener may answer a plain request from its bytes, before any hash is built
            fast_decided = false;
            {
                QoreHashNode* fast_info = nullptr;
                int fast_rc = serveFastRaw(reinterpret_cast<const char*>(raw->getPtr()), raw->size(), fast_info,
                    xsink);
                if (fast_rc) {
                    return fast_rc > 0 ? fast_info : nullptr;
                }
            }

            // Convert binary to string for HTTP header parsing
            size_t len = raw->size();
            char* buf = reinterpret_cast<char*>(raw->giveBuffer());
            char* nbuf = reinterpret_cast<char*>(qore_socket_header_text_realloc(buf, len + 1,
                "send-and-read-header"));
            if (!nbuf) {
                // the buffer has been freed; the exception can be handled, and the connection is not used again
                qore_socket_raise_recv_string_memory_error(xsink, len);
                phase = Phase::Error;
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;
            }
            nbuf[len] = '\0';
            SimpleRefHolder<QoreStringNode> hdrstr(new QoreStringNode(nbuf, len, len + 1, sock->getEncoding()));

            // Parse HTTP headers
            ReferenceHolder<QoreHashNode> info(new QoreHashNode(autoTypeInfo), xsink);
            ReferenceHolder<QoreHashNode> hdr(sock->priv->socket->priv->processHttpHeaderString(xsink, hdrstr,
                *info, QORE_SOURCE_SOCKET), xsink);
            if (*xsink) {
                phase = Phase::Error;
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;
            }

            // a route of the listener may answer the request here, on the I/O thread, without completing the
            // operation (and so without a callback on a worker thread); a request that the strict parser accepted
            // was matched already
            if (!fast_decided) {
                QoreHashNode* fast_info = nullptr;
                int fast_rc = serveFastRoute(*hdr, *info, fast_info, xsink);
                if (fast_rc) {
                    return fast_rc > 0 ? fast_info : nullptr;
                }
            }

            // Store result for getOutput()
            header_output = new QoreHashNode(autoTypeInfo);
            header_output->setKeyValue("hdr", hdr.release(), xsink);
            header_output->setKeyValue("info", info.release(), xsink);

            // Clear non-block mode now that we're done
            qore_socket_poll_claim::releaseLocked(this);

            phase = Phase::Complete;
            return nullptr;
        }

        default:
            return nullptr;
    }
}

// the value of a header of a parsed request as a string; false if the header is not there
static bool fast_route_header(const QoreHashNode* hdr, const char* name, std::string& value) {
    QoreValue v = hdr->getKeyValue(name);
    if (v.isNothing()) {
        return false;
    }
    QoreStringDataHelper str(v);
    value = str ? str.c_str() : "";
    return true;
}

int SocketSendAndReadHeaderPollOperation::serveFastRoute(const QoreHashNode* hdr, const QoreHashNode* hdr_info,
        QoreHashNode*& info,
        ExceptionSink* xsink) {
    // a draining server answers the request on the ordinary path, which closes the connection after the response
    // (qore#5899)
    if (sock->priv->http_draining.load(std::memory_order_acquire)) {
        return 0;
    }
    qore_socket_private* sp = sock->priv->socket->priv;
    std::shared_ptr<HttpFastContext> fast_ctx = sp->getFastContext();
    if (!fast_ctx) {
        return 0;
    }
    HttpFastContext::Snapshot fast = fast_ctx->get();
    std::shared_ptr<HttpFastRoutes>& routes = fast.routes;
    if (!routes) {
        return 0;
    }

#ifndef NDEBUG
    // debug builds: Qore code and blocking waits assert if reached from here
    FastRouteScope fast_route_scope;
#endif

    // this glue only reads the parsed header; the decision is made by the interpreter-free core
    std::string method, path, version, content_length, connection, tmp;
    fast_route_header(hdr, "method", method);
    fast_route_header(hdr, "path", path);
    fast_route_header(hdr, "http_version", version);
    HttpFastRequestView view;
    view.method = method;
    view.path = path;
    view.http_version = version;
    if (fast_route_header(hdr, "content-length", content_length)) {
        view.content_length = content_length;
    }
    if (fast_route_header(hdr, "connection", connection)) {
        view.connection = connection;
    }
    view.has_transfer_encoding = fast_route_header(hdr, "transfer-encoding", tmp);
    view.has_expect = fast_route_header(hdr, "expect", tmp);
    view.has_upgrade = fast_route_header(hdr, "upgrade", tmp) || fast_route_header(hdr, "http2-settings", tmp);
    // bytes of the next request are already buffered (buflen is the number of unread bytes in the buffer)
    view.pending = sp->buflen > 0;
    // text that the normal path refuses with 400 (qore#6554)
    view.invalid_text = !qore_http_target_text_valid(path.data(), path.size())
        || hdr_info->getKeyValue("invalid-field-name").getAsBool();

    int us;
    int64 epoch_s = q_epoch_us(us);
    HttpFastFallback why;
    bool close_after = false;
    std::shared_ptr<const std::string> wire = routes->match(view, epoch_s, why, &close_after, fast.extra);
    if (!wire) {
        return 0;
    }

    return startFastSend(std::move(wire), close_after, info, xsink);
}

int SocketSendAndReadHeaderPollOperation::serveFastRaw(const char* data, size_t size, QoreHashNode*& info,
        ExceptionSink* xsink) {
    // a draining server answers the request on the ordinary path, which closes the connection after the response
    // (qore#5899)
    if (sock->priv->http_draining.load(std::memory_order_acquire)) {
        return 0;
    }
    qore_socket_private* sp = sock->priv->socket->priv;
    std::shared_ptr<HttpFastContext> fast_ctx = sp->getFastContext();
    if (!fast_ctx) {
        return 0;
    }
    HttpFastContext::Snapshot fast = fast_ctx->get();
    std::shared_ptr<HttpFastRoutes>& routes = fast.routes;
    if (!routes) {
        return 0;
    }

#ifndef NDEBUG
    FastRouteScope fast_route_scope;
#endif

    HttpFastRequestView view;
    if (!HttpFastRequestParser::parse(data, size, view)) {
        // the normal parser decides
        return 0;
    }
    view.pending = sp->buflen > 0;
    // the strict parser accepts no "%" and no byte above 0x7f in the target and only token header names, so the
    // request has no text that the normal path refuses (qore#6554)
    assert(qore_http_target_text_valid(view.path.data(), view.path.size()));

    int us;
    int64 epoch_s = q_epoch_us(us);
    HttpFastFallback why;
    bool close_after = false;
    std::shared_ptr<const std::string> wire = routes->match(view, epoch_s, why, &close_after, fast.extra);
    if (!wire) {
        // the request was parsed and counted: it takes the normal path without being matched again
        fast_decided = true;
        return 0;
    }
    return startFastSend(std::move(wire), close_after, info, xsink);
}

int SocketSendAndReadHeaderPollOperation::startFastSend(std::shared_ptr<const std::string> wire, bool close_after,
        QoreHashNode*& info, ExceptionSink* xsink) {
    // a request that asked for the connection to be closed: the operation ends when the response is sent
    fast_close = close_after;
    // the operation does not complete for this request: its timeout, which covers one request, starts again
    timeout_renewal = true;

    // send the response with this operation's own send phase, then wait for the next request
    fast_wire = std::move(wire);
    buf = fast_wire->data();
    size = fast_wire->size();
    poll_state.reset(sock->priv->socket->startSend(xsink, buf, size));
    if (*xsink || !poll_state) {
        fast_wire.reset();
        phase = Phase::Error;
        qore_socket_poll_claim::releaseLocked(this);
        return -1;
    }
    phase = Phase::Sending;
    int rc = poll_state->continuePoll(xsink);
    if (*xsink) {
        fast_wire.reset();
        phase = Phase::Error;
        poll_state.reset();
        qore_socket_poll_claim::releaseLocked(this);
        return -1;
    }
    if (rc) {
        // the socket did not take it all: the send phase continues when it can
        info = getSocketPollInfoHash(xsink, rc);
        return 1;
    }
    poll_state.reset();
    fast_wire.reset();
    if (fast_close) {
        // the controller closes the connection when the operation completes in this phase
        phase = Phase::Closed;
        qore_socket_poll_claim::releaseLocked(this);
        info = nullptr;
        return 1;
    }
    info = enterIdle(xsink);
    return 1;
}

QoreHashNode* SocketSendAndReadHeaderPollOperation::enterIdle(ExceptionSink* xsink) {
    // The peer gets the full keep-alive interval after the last response byte.
    if (idle_ttl_ms > 0) {
        idle_timeout_ms = qore_http_idle_clock_ms() + idle_ttl_ms;
    }
#ifdef DEBUG
    // an idle time after a response, not the first wait of a connection (startPollIdleAndReadHttpHeader())
    if (size) {
        qore_dbg_http_idle_entered();
    }
#endif
    responded = true;
    phase = Phase::Idle;
    // the response was sent: a draining server closes the connection unless a request has arrived already, which is
    // then read and answered with Connection: close; the controller closes the connection when the operation
    // completes in the closed phase (qore#5899)
    if (sock->priv->http_draining.load(std::memory_order_acquire)) {
        int idle_rc = qore_socket_object_private(sock).checkIdleDataForAsyncPollLocked(xsink, true);
        if (*xsink || idle_rc <= 0) {
            phase = Phase::Closed;
            if (idle_rc < 0) {
                qore_socket_close_from_controller(sock->priv->socket);
            }
            qore_socket_poll_claim::releaseLocked(this);
            return nullptr;
        }
    }
    return qore_add_idle_deadline_poll_timeout(getSocketPollInfoHash(xsink, SOCK_POLLIN), idle_timeout_ms, xsink);
}

QoreValue SocketSendAndReadHeaderPollOperation::getOutput() const {
    AutoLocker al(sock->priv->m);
    return header_output.release();
}

SocketSendStreamAndReadHeaderPollOperation::SocketSendStreamAndReadHeaderPollOperation(ExceptionSink* xsink,
        BinaryNode* hdr_data, QoreSocketObject* sock, InputStream* is, QoreObject* is_obj,
        int64 content_length, int64 idle_timeout_ms, bool fused, bool chunked)
        : SocketPollSocketOperationBase(sock), header_data(hdr_data),
          hdr_buf(reinterpret_cast<const char*>(hdr_data->getPtr())),
          hdr_size(hdr_data->size()),
          input_stream(is),
          input_stream_obj(is_obj),
          content_length(content_length),
          chunked_encoding(chunked),
          fused(fused),
          idle_timeout_ms(idle_timeout_ms),
          idle_ttl_ms(std::max<int64>(0, idle_timeout_ms - qore_http_idle_clock_ms())), header_output(nullptr) {

    if (!is->isIoThreadSafe()) {
        xsink->raiseException("HTTP-STREAM-ERROR", "InputStream is not I/O thread safe");
        return;
    }

    stream_fd = qore_input_stream_pollable_descriptor(is, "HTTP-STREAM-ERROR", xsink);
    if (*xsink) {
        return;
    }
    is_pollable = stream_fd >= 0;

    AutoLocker al(sock->priv->m);

    // Throw an exception and exit if the object is no longer open or valid
    if (sock->priv->checkOpen(xsink)) {
        return;
    }

    if (!sock->priv->setNonBlock(xsink)) {
        poll_state.reset(sock->priv->socket->startSend(xsink, hdr_buf, hdr_size));
        if (!poll_state) {
            sock->priv->clearNonBlock();
        } else {
            set_non_block = true;
        }
    }
}

int64 SocketSendStreamAndReadHeaderPollOperation::getResponseSendProgress(bool& waiting_for_socket) const {
    AutoLocker al(sock->priv->m);
    if (phase != Phase::SendHeaders && phase != Phase::StreamBody) {
        return -1;
    }
    waiting_for_socket = bool(poll_state);
    int64 written = phase == Phase::StreamBody ? hdr_size + bytes_sent : 0;
    if (poll_state) {
        written += static_cast<SocketSendPollState*>(poll_state.get())->getBytesSent();
    }
    return std::max<int64>(0, written
        - qore_socket_private::getUnacknowledgedBytes(qore_socket_private::get(*sock->priv->socket)->sock));
}

const char* SocketSendStreamAndReadHeaderPollOperation::getStateImpl() const {
    switch (phase) {
        case Phase::SendHeaders: return "sending-headers";
        case Phase::StreamBody: return "streaming-body";
        case Phase::Idle: return "idle";
        case Phase::ReadingHeader: return "reading-header";
        case Phase::Complete: return "stream-complete";
        case Phase::Timeout: return "timeout";
        case Phase::Closed: return "closed";
        case Phase::Error: return "error";
        default: return "unknown";
    }
}

QoreHashNode* SocketSendStreamAndReadHeaderPollOperation::enterIdle(ExceptionSink* xsink) {
    // The peer gets the full keep-alive interval after the last response byte.
    if (idle_ttl_ms > 0) {
        idle_timeout_ms = qore_http_idle_clock_ms() + idle_ttl_ms;
    }
#ifdef DEBUG
    qore_dbg_http_idle_entered();
#endif
    phase = Phase::Idle;
    // the response was sent: a draining server closes the connection unless a request has arrived already, which is
    // then read and answered with Connection: close; the controller closes the connection when the operation
    // completes in the closed phase (qore#5899)
    if (sock->priv->http_draining.load(std::memory_order_acquire)) {
        int idle_rc = qore_socket_object_private(sock).checkIdleDataForAsyncPollLocked(xsink, true);
        if (*xsink || idle_rc <= 0) {
            phase = Phase::Closed;
            if (idle_rc < 0) {
                qore_socket_close_from_controller(sock->priv->socket);
            }
            qore_socket_poll_claim::releaseLocked(this);
            return nullptr;
        }
    }
    return qore_add_idle_deadline_poll_timeout(getSocketPollInfoHash(xsink, SOCK_POLLIN), idle_timeout_ms, xsink);
}

QoreHashNode* SocketSendStreamAndReadHeaderPollOperation::continuePoll(ExceptionSink* xsink) {
    QoreHashNode* rv = continuePollIntern(xsink);
    // a failed operation releases the stream in the thread that holds it, as the stream cannot be
    // released from another thread
    if ((*xsink || phase == Phase::Error) && input_stream) {
        // the error of the operation is reported; an error releasing the stream cannot be handled further
        ExceptionSink release_xsink;
        stream_claim.release(*input_stream, &release_xsink);
        release_xsink.clear();
        input_stream = nullptr;
    }
    return rv;
}

QoreHashNode* SocketSendStreamAndReadHeaderPollOperation::continuePollIntern(ExceptionSink* xsink) {
    SafeLocker al(sock->priv->m);
    if (sock->priv->checkOpen(xsink)) {
        phase = Phase::Error;
        return nullptr;
    }

    while (true) {
        switch (phase) {
            case Phase::SendHeaders: {
                if (!poll_state) {
                    phase = Phase::Error;
                    return nullptr;
                }
                // Drive the send poll state
                int rc = poll_state->continuePoll(xsink);
                if (*xsink) {
                    phase = Phase::Error;
                    poll_state.reset();
                    return nullptr;
                }
                if (rc) {
                    // Need more I/O for sending
                    return getSocketPollInfoHash(xsink, rc);
                }
                // Send complete — free send data and poll state, transition to StreamBody
                poll_state.reset();
                header_data.discard();
                phase = Phase::StreamBody;
                // If stream body has data to send, continue immediately
                continue;
            }

            case Phase::StreamBody: {
                // Handle InputStream thread reassignment (must be outside socket lock)
                if (stream_claim.startClaim()) {
                    al.unlock();
                    if (input_stream) {
                        stream_claim.claim(*input_stream, xsink);
                        if (*xsink) {
                            phase = Phase::Error;
                            return nullptr;
                        }
                    }
                    al.relock();
                    if (sock->priv->checkOpen(xsink)) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                }

                // If we have a chunk currently being sent, drive the send
                if (poll_state) {
                    int rc = poll_state->continuePoll(xsink);
                    if (*xsink) {
                        phase = Phase::Error;
                        poll_state.reset();
                        return nullptr;
                    }
                    if (rc) {
                        // Need more socket I/O for sending the current chunk.
                        return getSocketPollInfoHash(xsink, rc);
                    }
                    // Chunk sent successfully
                    poll_state.reset();
                    bytes_sent += current_chunk->size();
                    current_chunk = nullptr;
                }

                // Check if we've sent all the data
                if (chunked_encoding ? sent_terminal_chunk : (bytes_sent >= content_length)) {
                    // All data sent; unassign InputStream thread
                    if (input_stream) {
                        stream_claim.release(*input_stream, xsink);
                        input_stream = nullptr;
                    }
                    if (fused) {
                        return enterIdle(xsink);
                    }
                    // Non-fused: complete
                    qore_socket_poll_claim::releaseLocked(this);
                    phase = Phase::Complete;
                    return nullptr;
                }

                // Read the next chunk from InputStream
                int64 chunk_size;
                if (chunked_encoding) {
                    chunk_size = 65536;  // Read up to 64KB per chunk
                } else {
                    int64 remaining = content_length - bytes_sent;
                    chunk_size = remaining < 65536 ? remaining : 65536;
                }

                if (is_pollable) {
                    // Non-blocking read for pollable streams.
                    // Probe readiness without blocking,
                    // then readNonBlock() to get the data. This distinguishes:
                    // - poll ready + readNonBlock returns 0 → true EOF
                    // - poll not ready → would block, yield to event loop
                    assert(stream_fd >= 0);
                    int poll_rv = qore_socket_poll_fd_now(stream_fd, POLLIN, "HTTP-STREAM-ERROR", "stream", xsink);
                    if (poll_rv < 0) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                    if (poll_rv == 0) {
                        // Stream not ready — register fd with event loop
                        std::vector<std::pair<int, int>> extra_fds{{stream_fd, SOCK_POLLIN}};
                        return getSocketPollInfoHash(xsink, 0, extra_fds);
                    }

                    // Stream FD is readable — do non-blocking read
                    SimpleRefHolder<BinaryNode> chunk(new BinaryNode);
                    chunk->preallocate(chunk_size);
                    int64 count = input_stream->readNonBlock(
                        const_cast<void*>(chunk->getPtr()), chunk_size, xsink);
                    if (*xsink) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                    if (count <= 0) {
                        // poll said readable but readNonBlock returned 0 → true EOF
                        if (input_stream) {
                            stream_claim.release(*input_stream, xsink);
                            input_stream = nullptr;
                        }
                        if (chunked_encoding) {
                            // Send terminal chunk "0\r\n\r\n"
                            SimpleRefHolder<BinaryNode> term(new BinaryNode);
                            term->append("0\r\n\r\n", 5);
                            current_chunk = term.release();
                            sent_terminal_chunk = true;
                            // Fall through to start sending
                        } else {
                            if (bytes_sent < content_length) {
                                xsink->raiseException("HTTP-STREAM-ERROR",
                                    "InputStream EOF after " QLLD " bytes but Content-Length is " QLLD,
                                    bytes_sent, content_length);
                                phase = Phase::Error;
                                return nullptr;
                            }
                            // bytes_sent == content_length: normal completion
                            if (fused) {
                                return enterIdle(xsink);
                            }
                            qore_socket_poll_claim::releaseLocked(this);
                            phase = Phase::Complete;
                            return nullptr;
                        }
                    } else {
                        chunk->setSize(count);
                        if (chunked_encoding) {
                            // Frame as HTTP chunked: "<hex-size>\r\n<data>\r\n"
                            QoreString hex;
                            hex.sprintf("%x\r\n", (int)count);
                            SimpleRefHolder<BinaryNode> framed(new BinaryNode);
                            framed->append(hex.c_str(), hex.size());
                            framed->append(chunk->getPtr(), count);
                            framed->append("\r\n", 2);
                            current_chunk = framed.release();
                        } else {
                            current_chunk = chunk.release();
                        }
                    }
                } else {
                    // Non-pollable (memory streams) — readHelper never blocks
                    SimpleRefHolder<BinaryNode> raw_chunk(
                        input_stream->readHelper(chunk_size, xsink));
                    if (*xsink) {
                        phase = Phase::Error;
                        return nullptr;
                    }
                    if (!raw_chunk || !raw_chunk->size()) {
                        // EOF from non-pollable InputStream
                        if (input_stream) {
                            stream_claim.release(*input_stream, xsink);
                            input_stream = nullptr;
                        }
                        if (chunked_encoding) {
                            // Send terminal chunk
                            SimpleRefHolder<BinaryNode> term(new BinaryNode);
                            term->append("0\r\n\r\n", 5);
                            current_chunk = term.release();
                            sent_terminal_chunk = true;
                            // Fall through to start sending
                        } else {
                            if (bytes_sent < content_length) {
                                xsink->raiseException("HTTP-STREAM-ERROR",
                                    "InputStream provided " QLLD " bytes but Content-Length is " QLLD,
                                    bytes_sent, content_length);
                                phase = Phase::Error;
                                return nullptr;
                            }
                            // bytes_sent == content_length: normal completion
                            if (fused) {
                                return enterIdle(xsink);
                            }
                            qore_socket_poll_claim::releaseLocked(this);
                            phase = Phase::Complete;
                            return nullptr;
                        }
                    } else if (chunked_encoding) {
                        // Frame as HTTP chunked
                        QoreString hex;
                        hex.sprintf("%x\r\n", (int)raw_chunk->size());
                        SimpleRefHolder<BinaryNode> framed(new BinaryNode);
                        framed->append(hex.c_str(), hex.size());
                        framed->append(raw_chunk->getPtr(), raw_chunk->size());
                        framed->append("\r\n", 2);
                        current_chunk = framed.release();
                    } else {
                        current_chunk = raw_chunk.release();
                    }
                }

                // Start sending the chunk
                poll_state.reset(sock->priv->socket->startSend(xsink,
                    reinterpret_cast<const char*>(current_chunk->getPtr()), current_chunk->size()));
                if (*xsink || !poll_state) {
                    phase = Phase::Error;
                    return nullptr;
                }
                // Drive the send immediately
                continue;
            }

            case Phase::Idle: {
                // Check idle timeout
                // a deadline on the monotonic clock, which a step of the system clock does not move (#6150)
                int64 now_ms = qore_http_idle_clock_ms();
                if (idle_timeout_ms > 0 && now_ms > idle_timeout_ms) {
                    phase = Phase::Timeout;
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }
                int idle_rc = qore_socket_object_private(sock).checkIdleDataForAsyncPollLocked(xsink, true);
                if (*xsink || idle_rc < 0) {
                    phase = Phase::Closed;
                    qore_socket_close_from_controller(sock->priv->socket);
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }
                if (!idle_rc) {
                    // a draining server closes a connection that has no request; a request that arrived is read and
                    // answered with Connection: close (qore#5899)
                    if (sock->priv->http_draining.load(std::memory_order_acquire)) {
                        phase = Phase::Closed;
                        qore_socket_poll_claim::releaseLocked(this);
                        return nullptr;
                    }
                    return qore_add_idle_deadline_poll_timeout(getSocketPollInfoHash(xsink, SOCK_POLLIN),
                        idle_timeout_ms, xsink);
                }
                // Data is available — transition to header reading; the rest of a chunked body that was not read to its
                // end would be taken for the header (issue 7417)
                if (!sock->priv->socket->priv->checkHttpChunkedBodyFinished(xsink)) {
                    poll_state.reset(sock->priv->socket->startRecvUntilBytes(xsink, "\r\n\r\n", 4));
                }
                if (!*xsink && poll_state
                    && qore_socket_private::limitHttpRead(xsink, poll_state.get(),
                        sock->priv->socket->getMaxHeaderSize(), 0, "header")) {
                    poll_state.reset();
                }
                if (*xsink || !poll_state) {
                    phase = Phase::Error;
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }
                phase = Phase::ReadingHeader;
            }
            // fall through to drive header read immediately

            case Phase::ReadingHeader: {
                if (!poll_state) {
                    phase = Phase::Error;
                    return nullptr;
                }
                int rc = poll_state->continuePoll(xsink);
                if (*xsink) {
                    phase = Phase::Error;
                    poll_state.reset();
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }
                if (rc) {
                    // Need more I/O for header reading
                    return getSocketPollInfoHash(xsink, rc);
                }
                // Header read complete — parse it
                SimpleRefHolder<BinaryNode> raw(poll_state->takeOutput().get<BinaryNode>());
                poll_state.reset();

                // Convert binary to string for HTTP header parsing
                size_t len = raw->size();
                char* buf = reinterpret_cast<char*>(raw->giveBuffer());
                char* nbuf = reinterpret_cast<char*>(qore_socket_header_text_realloc(buf, len + 1,
                    "send-stream-and-read-header"));
                if (!nbuf) {
                    // the buffer has been freed; the exception can be handled, and the connection is not used again
                    qore_socket_raise_recv_string_memory_error(xsink, len);
                    phase = Phase::Error;
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }
                nbuf[len] = '\0';
                SimpleRefHolder<QoreStringNode> hdrstr(
                    new QoreStringNode(nbuf, len, len + 1, sock->getEncoding()));

                // Parse HTTP headers
                ReferenceHolder<QoreHashNode> info(new QoreHashNode(autoTypeInfo), xsink);
                ReferenceHolder<QoreHashNode> hdr(
                    sock->priv->socket->priv->processHttpHeaderString(xsink, hdrstr,
                        *info, QORE_SOURCE_SOCKET), xsink);
                if (*xsink) {
                    phase = Phase::Error;
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }

                // Store result for getOutput()
                header_output = new QoreHashNode(autoTypeInfo);
                header_output->setKeyValue("hdr", hdr.release(), xsink);
                header_output->setKeyValue("info", info.release(), xsink);

                // Clear non-block mode now that we're done
                qore_socket_poll_claim::releaseLocked(this);

                phase = Phase::Complete;
                return nullptr;
            }

            default:
                return nullptr;
        }
    }
}

QoreValue SocketSendStreamAndReadHeaderPollOperation::getOutput() const {
    AutoLocker al(sock->priv->m);
    return header_output.release();
}

#include "qore/intern/Http2Session.h"
#include "qore/intern/HttpClientDrainDebug.h"
#include "qore/intern/QoreSocketObjectPrivate.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreSandboxProvenance.h"

SocketHttp2ServerPollOperation::SocketHttp2ServerPollOperation(ExceptionSink* xsink, QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock) {
    AutoLocker al(sock->priv->m);

    // Check if socket is open and valid
    if (sock->priv->checkOpen(xsink)) {
        return;
    }

    // Set non-blocking mode
    if (sock->priv->setNonBlock(xsink)) {
        return;
    }
    set_non_block = true;

    // Check if there's already an HTTP/2 session stored in the socket (from a previous request)
    bool reused_session = false;
    if (sock->priv->socket->priv->h2_session) {
        // Reuse existing session (socket owns it)
        h2_session = sock->priv->socket->priv->h2_session;
        // Update max body size limit in case it changed since session was created
        h2_session->setMaxRequestBodySize(
            sock->priv->socket->priv->max_http2_body_size.load(std::memory_order_relaxed));
        reused_session = true;
    } else {
        // Initialize new HTTP/2 session and store it on the socket
        if (initSession(xsink)) {
            qore_socket_poll_claim::releaseLocked(this);
            return;
        }
    }

    // Set initial state based on whether we reused a session
    if (reused_session) {
        // Session already established - go directly to reading frames
        h2_state = H2S_READING;
    } else {
        // New session - need to exchange connection preface
        h2_state = H2S_SEND_PREFACE;
    }
}

SocketHttp2ServerPollOperation::~SocketHttp2ServerPollOperation() {
}

int SocketHttp2ServerPollOperation::initSession(ExceptionSink* xsink) {
    // Create server-side HTTP/2 session using the underlying QoreSocket's priv
    h2_session = Http2Session::createServer(sock->priv->socket->priv, xsink);
    if (!h2_session) {
        return -1;
    }
    // Apply socket-level HTTP/2 settings before the connection preface is sent
    h2_session->setEnableConnectProtocol(sock->priv->socket->priv->h2_enable_connect_protocol);
    // Propagate max request body size limit to the HTTP/2 session
    int64 max_http2_body_size = sock->priv->socket->priv->max_http2_body_size.load(std::memory_order_relaxed);
    if (max_http2_body_size > 0) {
        h2_session->setMaxRequestBodySize(max_http2_body_size);
    }
    // the bounds of the response bodies set on the socket before the session existed (qore#7653)
    {
        qore_socket_private* sp = sock->priv->socket->priv;
        if (sp->h2_send_bound_set.load(std::memory_order_acquire)) {
            h2_session->setInputStreamSendBound(sp->h2_send_bound_min_rate.load(std::memory_order_relaxed),
                sp->h2_send_bound_window_ms.load(std::memory_order_relaxed),
                sp->h2_send_bound_stall_ms.load(std::memory_order_relaxed));
        }
    }
    // Store session on socket for shared access
    sock->priv->socket->priv->h2_session = h2_session;
    return 0;
}

QoreHashNode* SocketHttp2ServerPollOperation::checkHeadersOnlyDispatch(bool& handled,
        ExceptionSink* xsink) {
    handled = false;
    if (!headers_only) {
        return nullptr;
    }
    // Atomically find a headers-ready stream, copy it, and mark dispatched
    cached_stream = h2_session->takeHeadersReadyStreamCopy();
    if (!cached_stream) {
        // No headers-ready stream yet
        return nullptr;
    }
    handled = true;
    h2_state = H2S_HEADERS_READY;
    qore_socket_poll_claim::release(this);
    return nullptr;
}

// see the definition below (qore#7280)
static QoreHashNode* h2_with_input_stream_poll_timeout(QoreHashNode* rv, Http2Session& session, ExceptionSink* xsink);

QoreHashNode* SocketHttp2ServerPollOperation::continuePoll(ExceptionSink* xsink) {
    auto clear_non_block = [&]() {
        qore_socket_poll_claim::release(this);
    };

    auto set_non_block_if_needed = [&]() -> bool {
        if (!set_non_block) {
            AutoLocker al(sock->priv->m);
            if (!set_non_block) {
                if (sock->priv->setNonBlock(xsink)) {
                    return true;
                }
                set_non_block = true;
            }
        }
        return false;
    };

    {
        AutoLocker al(sock->priv->m);
        if (!sock->priv->socket->priv->isOpen()) {
            xsink->raiseException("HTTP2-ERROR", "socket closed during poll operation");
            return nullptr;
        }
    }

    // Always flush pending data first (e.g., response frames queued by handler
    // thread via submitHttp2Response + wakeSocket, or SETTINGS_ACK / WINDOW_UPDATE
    // generated during prior frame processing).  Without this, responses sit in
    // nghttp2's send buffer until the next incoming data triggers a read.
    if (h2_session && (h2_session->hasPendingData() || h2_session->wantWrite())) {
        h2_session->sendPendingData(0, xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    while (true) {
        switch (h2_state) {
            case H2S_SEND_PREFACE: {
                // Send server connection preface (SETTINGS frame)
                int rv = h2_session->sendConnectionPrefaceNonBlocking(xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (rv < 0) {
                    return nullptr;
                }
                if (rv == SOCK_POLLIN || rv == SOCK_POLLOUT) {
                    return getSocketPollInfoHash(xsink, rv);
                }
                h2_state = H2S_RECV_PREFACE;
                // Fall through to receive preface
            }

            case H2S_RECV_PREFACE:
            case H2S_READING: {
                // Headers-only mode: check for streams with HEADERS complete but not yet dispatched
                {
                    bool handled = false;
                    QoreHashNode* rv = checkHeadersOnlyDispatch(handled, xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (handled) {
                        return rv;
                    }
                }

                // If another thread already completed a stream, return it immediately
                if (h2_session->hasCompletedStreams()) {
                    // A completed request is independent of other streams' pending output.
                    // The persistent connection keeps that output for its next I/O pass.
                    // Dequeue the completed stream now so getOutput() is idempotent
                    cached_stream = h2_session->takeCompletedStream();
                    h2_state = H2S_REQUEST_READY;
                    clear_non_block();
                    return nullptr;
                }
                // Try to receive data
                int read_events = SOCK_POLLIN;
                int rv = h2_session->receiveData(0, xsink, &read_events);
                printd(5, "H2S_READING: receiveData rv=%d hasActiveIS=%d\n",
                    rv, h2_session->hasActiveStreamInputStreams());
                if (*xsink) {
                    return nullptr;
                }
                // Read from any pending InputStreams and submit data to session
                // (must happen regardless of receiveData result — handler threads
                // may have registered InputStreams via submitHttp2StreamingResponseWithStream)
                if (h2_session->hasActiveStreamInputStreams()) {
                    h2_session->processStreamInputStreams(xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                }

                if (read_events) {
                    // Would block on recv - also try to send pending response data
                    // (responses may have been queued by handler threads via submitResponse)
                    int srv = h2_session->sendPendingData(0, xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (srv == SOCK_POLLIN || srv == SOCK_POLLOUT) {
                        // a client that stops reading leaves the socket unwritable: the bounds of the pumped bodies
                        // are checked in time all the same (qore#7280)
                        return h2_with_input_stream_poll_timeout(getSocketPollInfoHash(xsink, read_events | srv),
                            *h2_session, xsink);
                    }
                    // Always read; add write if there are pending sends
                    int events = read_events;
                    // not for every pumped InputStream: one that cannot progress until the peer sends a frame
                    // would make this operation run continuously while the socket is writable (qore#7435)
                    if (h2_session->hasPendingData() || h2_session->wantWrite()
                            || h2_session->needsInputStreamPass()) {
                        events |= SOCK_POLLOUT;
                    }

                    // Collect extra fds from active pollable InputStreams
                    std::vector<std::pair<int, int>> extra_fds;
                    h2_session->getExtraFds(extra_fds);
                    return h2_with_input_stream_poll_timeout(!extra_fds.empty()
                        ? getSocketPollInfoHash(xsink, events, extra_fds)
                        : getSocketPollInfoHash(xsink, events), *h2_session, xsink);
                }
                if (rv == 1) {
                    // Connection closed by peer - check if we have a completed request first
                    if (!h2_session->hasCompletedStreams()) {
                        peer_closed = true;
                        // Do NOT set H2S_REQUEST_READY: there are no completed streams to
                        // return, so goalReached() should return false.  The caller will see
                        // continuePoll() -> nullptr with goalReached() == false and handle
                        // the connection closure.
                        clear_non_block();
                        return nullptr;
                    }
                    // Fall through to handle the completed request
                }

                // Headers-only mode: check for headers-ready streams after receiving data
                {
                    bool handled = false;
                    QoreHashNode* hrv = checkHeadersOnlyDispatch(handled, xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (handled) {
                        return hrv;
                    }
                }

                // Check if we have a completed request
                if (h2_session->hasCompletedStreams()) {
                    // A completed request is independent of other streams' pending output.
                    // The persistent connection keeps that output for its next I/O pass.
                    // Dequeue the completed stream now so getOutput() is idempotent
                    cached_stream = h2_session->takeCompletedStream();
                    h2_state = H2S_REQUEST_READY;
                    // Goal reached - clear non-block flag so subsequent operations can proceed
                    clear_non_block();
                    return nullptr;
                }

                // Need to send any pending data (like SETTINGS ACK)
                rv = h2_session->sendPendingData(0, xsink);
                if (*xsink) {
                    return nullptr;
                }
                // sendPendingData returns:
                //   0: success
                //   SOCK_POLLIN: need to poll for read (TLS renegotiation)
                //   SOCK_POLLOUT: need to poll for write
                //   -1: error (exception set)
                if (rv == SOCK_POLLIN || rv == SOCK_POLLOUT) {
                    return h2_with_input_stream_poll_timeout(
                        getSocketPollInfoHash(xsink, (read_events ? read_events : SOCK_POLLIN) | rv), *h2_session,
                        xsink);
                }

                // If we were receiving preface, move to reading state
                if (h2_state == H2S_RECV_PREFACE) {
                    h2_state = H2S_READING;
                }

                // Always include POLLIN to continue reading new requests.
                // Add POLLOUT when there are pending response sends or active
                // InputStreams that need to be read and flushed.
                {
                    int events = read_events ? read_events : SOCK_POLLIN;
                    // not for every pumped InputStream: one that cannot progress until the peer sends a frame
                    // would make this operation run continuously while the socket is writable (qore#7435)
                    if (h2_session->hasPendingData() || h2_session->wantWrite()
                            || h2_session->needsInputStreamPass()) {
                        events |= SOCK_POLLOUT;
                    }

                    // Collect extra fds from active pollable InputStreams
                    std::vector<std::pair<int, int>> extra_fds;
                    h2_session->getExtraFds(extra_fds);
                    return h2_with_input_stream_poll_timeout(!extra_fds.empty()
                        ? getSocketPollInfoHash(xsink, events, extra_fds)
                        : getSocketPollInfoHash(xsink, events), *h2_session, xsink);
                }
            }

            case H2S_REQUEST_READY:
                // If there are more completed streams, dequeue the next one
                if (h2_session->hasCompletedStreams()) {
                    cached_stream = h2_session->takeCompletedStream();
                    clear_non_block();
                    return nullptr;
                }
                // All completed streams consumed - transition back to reading
                // so the same operation can be reused for multiplexing
                cached_stream.reset();
                h2_state = H2S_READING;
                if (set_non_block_if_needed()) {
                    return nullptr;
                }
                continue;

            case H2S_HEADERS_READY:
                // Headers-only dispatch complete - transition back to reading
                // so the operation can be reused for the next request
                cached_stream.reset();
                h2_state = H2S_READING;
                if (set_non_block_if_needed()) {
                    return nullptr;
                }
                continue;

            default:
                xsink->raiseException("HTTP2-ERROR", "unexpected state: %d", h2_state);
                return nullptr;
        }
    }
}

QoreValue SocketHttp2ServerPollOperation::getOutput() const {
    if (h2_state != H2S_REQUEST_READY && h2_state != H2S_HEADERS_READY) {
        return QoreValue();
    }
    if (peer_closed) {
        return QoreValue();
    }
    // cached_stream is dequeued in continuePoll() when transitioning to H2S_REQUEST_READY
    if (!cached_stream) {
        return QoreValue();
    }
    // Skip streams reset at protocol level (e.g., CONNECT without ENABLE_CONNECT_PROTOCOL)
    // The RST_STREAM was already sent by nghttp2 via sendPendingData()
    if (cached_stream->reset) {
        return QoreValue();
    }

    const_cast<SocketHttp2ServerPollOperation*>(this)->stream_id = cached_stream->stream_id;

    // Build output hash from cached stream info (idempotent - safe to call multiple times)
    QoreHashNode* result = new QoreHashNode(autoTypeInfo);
    result->setKeyValue("method", new QoreStringNode(cached_stream->method), nullptr);
    result->setKeyValue("path", new QoreStringNode(cached_stream->path), nullptr);
    result->setKeyValue("stream_id", cached_stream->stream_id, nullptr);

    // Build headers hash (lowercase names, handle duplicate headers per RFC 7540)
    QoreHashNode* headers = httpMultiHeadersToQoreHash(cached_stream->headers, true);
    result->setKeyValue("headers", headers, nullptr);

    // Body as binary
    if (!cached_stream->body.empty()) {
        BinaryNode* body = new BinaryNode();
        body->append(cached_stream->body.data(), cached_stream->body.size());
        result->setKeyValue("body", body, nullptr);
    }

    // Add pseudo-headers if present
    if (!cached_stream->authority.empty()) {
        result->setKeyValue("authority", new QoreStringNode(cached_stream->authority), nullptr);
    }
    if (!cached_stream->scheme.empty()) {
        result->setKeyValue("scheme", new QoreStringNode(cached_stream->scheme), nullptr);
    }
    // RFC 8441: Add :protocol pseudo-header for extended CONNECT
    if (!cached_stream->connect_protocol.empty()) {
        // obs-text is given in ISO-8859-1 (qore#6554)
        headers->setKeyValue(":protocol", qore_http_field_value_string(cached_stream->connect_protocol.data(),
            cached_stream->connect_protocol.size()), nullptr);
    }

    // Include trailers from client if present (e.g., gRPC client-streaming)
    if (!cached_stream->trailers.empty()) {
        QoreHashNode* trailers_hash = httpMultiHeadersToQoreHash(cached_stream->trailers, true);
        result->setKeyValue("trailers", trailers_hash, nullptr);
    }

    // Indicate headers-only dispatch (stream still in map for incremental reading)
    if (h2_state == H2S_HEADERS_READY) {
        result->setKeyValue("hdr", true, nullptr);
        // Indicate whether END_STREAM was on the HEADERS frame itself (no body expected)
        if (cached_stream->headers_end_stream) {
            result->setKeyValue("headers_end_stream", true, nullptr);
        }
    }

    return result;
}

Http2SessionPtr SocketHttp2ServerPollOperation::takeSession() {
    return nullptr;
}

SocketHttp2SendResponsePollOperation::SocketHttp2SendResponsePollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock, const Http2SessionPtr& h2_session_param, int32_t stream_id, int status_code,
        const QoreHashNode* headers, const BinaryNode* body, bool is_connect, bool defer_init)
        : SocketPollSocketOperationBase(sock), h2_session(h2_session_param), stream_id(stream_id),
          status_code(status_code), is_connect(is_connect) {

    // Build headers as vector of pairs to support duplicate header names (e.g., set-cookie)
    qore_get_http_header_pairs(headers, hdr_pairs);

    init(xsink, defer_init);
    if (*xsink) {
        return;
    }

    if (body && body->size()) {
        this->body = new BinaryNode;
        this->body->append(body->getPtr(), body->size());
    }
}

SocketHttp2SendResponsePollOperation::~SocketHttp2SendResponsePollOperation() {
}

void SocketHttp2SendResponsePollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

int SocketHttp2SendResponsePollOperation::initLocked(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }
    initialized = true;

    Http2SessionPtr session_ref = sock->priv->socket->priv->h2_session.get();
    Http2Session* session = session_ref.get();
    if (!session) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session available; startPollSendHttp2Response() must be "
            "called after startPollReadHttp2Request() completes on an active HTTP/2 connection");
        return -1;
    }
    h2_session = sock->priv->socket->priv->h2_session;

    if (sock->priv->checkOpen(xsink)) {
        return -1;
    }

    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_ALL, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink);
    if (rc) {
        return -1;
    }
    set_non_block = true;
    return 0;
}

QoreHashNode* SocketHttp2SendResponsePollOperation::continuePoll(ExceptionSink* xsink) {
    auto clear_non_block = [&]() {
        qore_socket_poll_claim::release(this);
    };

    if (!initialized) {
        AutoLocker al(sock->priv->m);
        if (initLocked(xsink)) {
            return nullptr;
        }
    }

    {
        AutoLocker al(sock->priv->m);
        if (!sock->priv->socket->priv->isOpen()) {
            xsink->raiseException("HTTP2-ERROR", "socket closed during poll operation");
            return nullptr;
        }
    }

    Http2Session* session = h2_session.get();
    if (!session) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 session no longer available");
        return nullptr;
    }

    while (true) {
        switch (h2_state) {
            case H2S_NONE: {
                int rv;
                if (is_connect) {
                    // RFC 8441: CONNECT response (WebSocket over HTTP/2) - no body, no END_STREAM
                    if (q_env_is_set("QORE_HTTP2_DEBUG")) {
                        fprintf(stderr, "HTTP2 DEBUG: send CONNECT response stream=%d status=%d\n",
                            stream_id, status_code);
                        fflush(stderr);
                    }
                    rv = session->submitConnectResponse(stream_id, status_code, hdr_pairs, xsink);
                } else {
                    const void* body_ptr = body ? body->getPtr() : nullptr;
                    size_t body_len = body ? body->size() : 0;
                    printd(5, "SocketHttp2SendResponsePollOperation() submitting response stream_id=%d "
                        "status=%d body_len=%zu\n", stream_id, status_code, body_len);
                    rv = session->submitResponse(stream_id, status_code, hdr_pairs, body_ptr, body_len, xsink);
                }
                if (rv != 0 && !*xsink) {
                    xsink->raiseException("HTTP2-ERROR", "failed to submit HTTP/2 response: rv=%d", rv);
                }
                if (*xsink) {
                    return nullptr;
                }

                printd(5, "SocketHttp2SendResponsePollOperation() submitResponse succeeded, want_write=%d\n",
                    nghttp2_session_want_write(session->getSession()));
                h2_state = H2S_SENDING;
                continue;
            }

            case H2S_SENDING: {
                // Send pending data using proper async I/O (non-blocking)
                int rv = session->sendPendingData(0, xsink);
                if (*xsink) {
                    return nullptr;
                }
                // sendPendingData returns:
                //   0: success
                //   SOCK_POLLIN: need to poll for read (TLS renegotiation)
                //   SOCK_POLLOUT: need to poll for write
                //   -1: error (exception set)
                if (rv == SOCK_POLLIN || rv == SOCK_POLLOUT) {
                    // Need to poll for the direction SSL indicated
                    return getSocketPollInfoHash(xsink, rv);
                }

                // Check if there's still data in our buffer that wasn't sent yet
                if (session->hasPendingData()) {
                    // More data in buffer - poll for POLLOUT and retry
                    return getSocketPollInfoHash(xsink, SOCK_POLLOUT);
                }

                // Check if nghttp2 has more data to produce
                if (session->wantWrite()) {
                    continue;
                }

                // Data has been written to the socket buffer - transition to FLUSHING
                // to poll for POLLOUT one more time and verify all data is sent
                h2_state = H2S_FLUSHING;
                return getSocketPollInfoHash(xsink, SOCK_POLLOUT);
            }

            case H2S_FLUSHING: {
                // After POLLOUT, try to send any remaining buffered data (non-blocking)
                // Try to send any remaining data (non-blocking)
                int rv = session->sendPendingData(0, xsink);

                if (*xsink) {
                    return nullptr;
                }

                // sendPendingData returns:
                //   0: success
                //   SOCK_POLLIN: need to poll for read (TLS renegotiation)
                //   SOCK_POLLOUT: need to poll for write
                //   -1: error (exception set)
                if (rv == SOCK_POLLIN || rv == SOCK_POLLOUT) {
                    // SSL/socket would block - need to poll for the indicated direction
                    return getSocketPollInfoHash(xsink, rv);
                }

                // Check if there's still data in our send buffer that wasn't sent yet
                if (session->hasPendingData()) {
                    // More data in buffer - poll for POLLOUT and retry
                    return getSocketPollInfoHash(xsink, SOCK_POLLOUT);
                }

                if (session->wantWrite()) {
                    // nghttp2 has more data to produce (flow control, etc.)
                    h2_state = H2S_SENDING;
                    continue;
                }

                // All done - both nghttp2 and our buffer are empty
                h2_state = H2S_SENT;
                // Goal reached - clear non-block flag so subsequent operations can proceed
                clear_non_block();
                return nullptr;
            }

            case H2S_SENT:
                // Goal reached - clear non-block flag so subsequent operations can proceed
                clear_non_block();
                return nullptr;

            default:
                xsink->raiseException("HTTP2-ERROR", "unexpected state: %d", h2_state);
                return nullptr;
        }
    }
}

Http2SessionPtr SocketHttp2SendResponsePollOperation::takeSession() {
    // Session is now managed by socket, not this operation
    return nullptr;
}

SocketHttp2SendStreamingResponsePollOperation::SocketHttp2SendStreamingResponsePollOperation(
        ExceptionSink* xsink, QoreSocketObject* sock, int32_t stream_id, int status_code,
        const QoreHashNode* headers, InputStream* input_stream, QoreObject* input_stream_obj,
        int64 chunk_size)
        : SocketPollSocketOperationBase(sock), stream_id(stream_id),
          status_code(status_code),
          input_stream(input_stream), input_stream_obj(input_stream_obj),
          chunk_size(chunk_size > 0 ? chunk_size : 16384),
          is_pollable(false) {

    if (!input_stream->isIoThreadSafe()) {
        xsink->raiseException("HTTP-STREAM-ERROR", "InputStream is not I/O thread safe");
        return;
    }

    stream_fd = qore_input_stream_pollable_descriptor(input_stream, "HTTP-STREAM-ERROR", xsink);
    if (*xsink) {
        return;
    }
    is_pollable = stream_fd >= 0;

    AutoLocker al(sock->priv->m);

    // Get HTTP/2 session from socket
    Http2SessionPtr session_ref = sock->priv->socket->priv->h2_session.get();
    Http2Session* session = session_ref.get();
    if (!session) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session available; "
            "startPollSendHttp2StreamingResponse() must be called after "
            "startPollReadHttp2Request() completes on an active HTTP/2 connection");
        return;
    }
    h2_session = sock->priv->socket->priv->h2_session;

    if (sock->priv->checkOpen(xsink)) {
        return;
    }

    if (sock->priv->setNonBlock(xsink)) {
        return;
    }
    set_non_block = true;

    // Build headers map; extract Content-Length for short-stream detection
    // so EOF before the declared length can be reported to the peer via
    // RST_STREAM (matching the H1 "server closes the connection" behavior).
    qore_get_http_header_pairs(headers, header_pairs);
    if (const std::string* cl_val = qore_find_http_header(header_pairs, "content-length")) {
        const char* str_val = cl_val->c_str();
        char* endptr = nullptr;
        long long cl = strtoll(str_val, &endptr, 10);
        if (endptr != str_val && cl >= 0) {
            content_length = cl;
        }
    }

    // Thread affinity ownership chain for the InputStream:
    //   1. Handler thread creates the InputStream (owns thread affinity)
    //   2. QPP method startPollSendHttp2StreamingResponse() constructs this operation,
    //      then calls body->unassignThread() to release affinity from the handler thread
    //   3. On first continuePoll() call (from the I/O worker thread), stream_claim assigns the
    //      stream to the worker thread (PollOperationStreamClaim)
    //   4. Headers are submitted, and all subsequent reads happen on that worker
    //      thread until completion; the stream is released for that thread when the operation
    //      is done, fails, or is aborted or released (from any thread, qore#8512).
}

SocketHttp2SendStreamingResponsePollOperation::~SocketHttp2SendStreamingResponsePollOperation() {
}

QoreHashNode* SocketHttp2SendStreamingResponsePollOperation::continuePoll(ExceptionSink* xsink) {
    QoreHashNode* rv = continuePollIntern(xsink);
    if (Http2Session* session = h2_session.get()) {
        // the progress of the response renews the controller's timeout while the connection's bounds are set, which
        // then bounds the time without progress, and the connection's minimum rate the progress (qore#7280)
        checkProgress(*session);
        // a response that is done or has failed waits for its client no more
        if (!rv) {
            if (*xsink) {
                endRateWaitOnRelease();
            } else {
                endClientWait(*session);
            }
        }
    }
    // a failed operation releases the stream at once, in the thread that holds it; so does one that is done, which a
    // wrapping operation can abort later from another thread (qore#7280); an abort or a release in another thread
    // releases the stream for the thread that holds it (qore#8496)
    if ((*xsink || (!rv && ss_state == SS_DONE)) && input_stream) {
        // the error of the operation is reported; an error releasing the stream cannot be handled further
        ExceptionSink release_xsink;
        stream_claim.release(*input_stream, &release_xsink);
        release_xsink.clear();
        input_stream = nullptr;
    }
    return rv;
}

// sets the poll timeout of an operation's poll info to at most the given time in milliseconds
static void poll_info_limit_timeout(QoreHashNode& rv, int ms, ExceptionSink* xsink) {
    QoreValue ptv = rv.getKeyValue("poll_timeout_ms");
    if (ptv.isNullOrNothing() || ptv.getAsBigInt() > ms) {
        rv.setKeyValue("poll_timeout_ms", static_cast<int64>(ms), xsink);
    }
}

// a streamed response that waits for its client is bounded by the connection's minimum rate while the connection's
// bounds are set, as the sends of handler threads (Socket::checkHttp2StreamSendRate()) and the bodies that the I/O
// thread pumps are (qore#7280)
QoreHashNode* SocketHttp2SendStreamingResponsePollOperation::waitForClient(QoreHashNode* rv, Http2Session& session,
        ExceptionSink* xsink) {
    if (!rv || !session.hasInputStreamSendBound()) {
        return rv;
    }
    rate_waiting = true;
    // the rate of the connection is that of its bounds; the bodies that a verdict ends are ended by the connection's
    // operation, which their bounds wake in time
    bool verdict;
    bool ended = session.checkStreamSendRate(stream_id, true, 0, 0, verdict);
    if (verdict) {
        endRateEndedBodies(session);
    }
    if (ended) {
        rv->deref(xsink);
        endForRate(session, xsink);
        return nullptr;
    }
    // checked again in time without a socket event: a client that takes nothing sends nothing
    int ms = session.getSendRateCheckIntervalMs();
    if (ms >= 0) {
        poll_info_limit_timeout(*rv, ms, xsink);
    }
    return rv;
}

bool SocketHttp2SendStreamingResponsePollOperation::endClientWait(Http2Session& session) {
    if (!rate_waiting) {
        return false;
    }
    rate_waiting = false;
    bool verdict;
    bool rv = session.checkStreamSendRate(stream_id, false, 0, 0, verdict);
    if (verdict) {
        endRateEndedBodies(session);
    }
    return rv;
}

void SocketHttp2SendStreamingResponsePollOperation::endRateEndedBodies(Http2Session& session) {
    // a verdict of this operation also ends the connection's other waiting bodies, which otherwise wait for the
    // connection's own operation: this operation runs on the I/O thread, so it resets those whose end is not in the
    // connection's send buffer yet and sends their RST_STREAM frames at once.  A body whose end is already buffered
    // can only be ended with the connection: it is left for the connection's operation, which ends the connection
    // with HTTP2-SEND-BOUND-ERROR; this operation reports only its own error
    session.endRateEndedBodiesWithoutBufferedEnd();
    ExceptionSink send_xsink;
    session.sendPendingData(0, &send_xsink);
    // an error writing the frames is the connection's; it is found by its next operation
    send_xsink.clear();
}

void SocketHttp2SendStreamingResponsePollOperation::endForRate(Http2Session& session, ExceptionSink* xsink) {
    rate_waiting = false;
    long long min_rate = static_cast<long long>(session.getSendMinRate());
    qore_async_io_log(QORE_LOG_LEVEL_WARN, "HTTP/2 response on stream %d ended: the client took less than the minimum "
        "rate of %lld bytes/s", stream_id, min_rate);
    // the stream is reset, which releases its buffered data; the error of the reset cannot be handled further
    ExceptionSink rst_xsink;
    qore_socket_object_private(sock).resetHttp2StreamAsync(stream_id, NGHTTP2_CANCEL, &rst_xsink);
    rst_xsink.clear();
    xsink->raiseException("STREAM-SEND-TIMEOUT", "HTTP/2 stream %d: the client took less than the minimum rate of "
        "%lld bytes/s; " QLLD " bytes of the response were read from its InputStream", stream_id, min_rate,
        (int64)bytes_sent);
}

void SocketHttp2SendStreamingResponsePollOperation::endRateWaitOnRelease() {
    if (rate_waiting) {
        rate_waiting = false;
        if (Http2Session* session = h2_session.get()) {
            session->endStreamSendRateWait(stream_id);
        }
    }
}

void SocketHttp2SendStreamingResponsePollOperation::checkProgress(Http2Session& session) {
    if (!session.hasInputStreamSendBound()) {
        return;
    }
    // the bytes of the stream that nghttp2 has taken within the client's credit for it, and those read from the
    // source: the progress of this response alone, not that of the connection's other streams, so that a stream that
    // the client gives no credit is not kept by another one that moves (data that the client does not take is not
    // read, as the stream's flow control holds it); a stream that is gone has made no more progress
    int64_t taken = session.streamTakenBytes(stream_id);
    uint64_t progress = (taken > 0 ? static_cast<uint64_t>(taken) : 0) + static_cast<uint64_t>(bytes_sent);
    if (progress > last_progress) {
        last_progress = progress;
        timeout_renewal = true;
    }
}

// a connection with a pumped response body waiting for its client is woken to check the bounds of the body even without
// a socket event (qore#7280)
static QoreHashNode* h2_with_input_stream_poll_timeout(QoreHashNode* rv, Http2Session& session, ExceptionSink* xsink) {
    if (rv) {
        int ms = session.getInputStreamPollTimeoutMs();
        if (ms >= 0) {
            rv->setKeyValue("poll_timeout_ms", ms, xsink);
        }
    }
    return rv;
}

// Streaming and flush operations also own incoming flow-control frames when driven without
// a server reader. An unrelated stream can make progress even while our current DATA is blocked.
static int http2_flush_with_input(Http2Session& session, ExceptionSink* xsink) {
    int write_events = session.sendPendingData(0, xsink);
    if (write_events <= 0) {
        return write_events;
    }
    int read_events;
    int rv = session.receiveData(0, xsink, &read_events);
    if (rv == 1) {
        xsink->raiseException("HTTP2-ERROR", "connection closed with outstanding HTTP/2 output");
        return -1;
    }
    if (rv < 0) {
        return -1;
    }
    // output whose TLS write waited for a TLS read is written again now that the read has run, as in
    // SocketHttp2ClientMultiplexPollOperation::continuePoll() (qore#8058)
    if (write_events == SOCK_POLLIN) {
        write_events = session.sendPendingData(0, xsink);
        if (write_events <= 0) {
            return write_events;
        }
    }
    return write_events | (read_events ? read_events : SOCK_POLLIN);
}

QoreHashNode* SocketHttp2SendStreamingResponsePollOperation::continuePollIntern(ExceptionSink* xsink) {
    // Reassign the input stream to the current (worker) thread on first call
    if (stream_claim.startClaim()) {
        if (input_stream) {
            stream_claim.claim(*input_stream, xsink);
            if (*xsink) return nullptr;
        }
    }

    auto clear_non_block = [&]() {
        qore_socket_poll_claim::release(this);
    };

    {
        AutoLocker al(sock->priv->m);
        if (!sock->priv->socket->priv->isOpen()) {
            xsink->raiseException("HTTP2-ERROR", "socket closed during poll operation");
            return nullptr;
        }
    }

    Http2Session* session = h2_session.get();
    if (!session) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 session no longer available");
        return nullptr;
    }

    while (true) {
        switch (ss_state) {
            case SS_SUBMIT_HEADERS: {
                // Submit streaming response (headers only, deferred data provider)
                int rv = session->submitResponseStreaming(stream_id, status_code, header_pairs, xsink);
                if (rv != 0 && !*xsink) {
                    xsink->raiseException("HTTP2-ERROR", "failed to submit HTTP/2 streaming response: rv=%d", rv);
                }
                if (*xsink) {
                    return nullptr;
                }

                printd(5, "SocketHttp2SendStreamingResponsePollOperation() headers submitted stream_id=%d\n",
                    stream_id);
                ss_state = SS_READ_CHUNK;
                continue;
            }

            case SS_READ_CHUNK: {
                if (eof) {
                    // If a Content-Length was declared and we've sent fewer
                    // bytes than promised, the InputStream ran out early.
                    // Send RST_STREAM with INTERNAL_ERROR so the client sees
                    // a concrete H2 stream error instead of an END_STREAM
                    // carrying truncated data (which would otherwise be
                    // indistinguishable from a valid short response and
                    // surface as FUTURE-TIMEOUT on the client when the H2
                    // layer keeps waiting for the declared byte count).
                    // Mirrors the H1 behavior at QoreSocket.cpp:7376-7382
                    // (HTTP-STREAM-ERROR + Phase::Error + connection close).
                    if (content_length >= 0 && bytes_sent < content_length) {
                        ExceptionSink rst_xsink;
                        qore_socket_object_private(sock).resetHttp2StreamAsync(stream_id, NGHTTP2_INTERNAL_ERROR, &rst_xsink);
                        rst_xsink.clear();
                        xsink->raiseException("HTTP-STREAM-ERROR",
                            "InputStream provided " QLLD " bytes but "
                            "Content-Length is " QLLD,
                            (int64)bytes_sent, (int64)content_length);
                        return nullptr;
                    }
                    // Send END_STREAM
                    int rv = session->sendStreamData(stream_id, nullptr, 0, true, xsink);
                    if (*xsink) return nullptr;
                    if (rv != 0) {
                        xsink->raiseException("HTTP2-ERROR", "failed to send END_STREAM");
                        return nullptr;
                    }
                    ss_state = SS_FLUSH;
                    continue;
                }

                if (is_pollable) {
                    // Non-blocking read for pollable streams.
                    // Probe readiness without blocking,
                    // then readNonBlock() to get the data. This distinguishes:
                    // - poll ready + readNonBlock returns 0 → true EOF
                    // - poll not ready → would block, yield to event loop for socket I/O
                    assert(stream_fd >= 0);
                    int poll_rv = qore_socket_poll_fd_now(stream_fd, POLLIN, "HTTP2-ERROR", "stream", xsink);
                    if (poll_rv < 0) {
                        // Send RST_STREAM to notify client of the error
                        ExceptionSink rst_xsink;
                        qore_socket_object_private(sock).resetHttp2StreamAsync(stream_id, NGHTTP2_INTERNAL_ERROR, &rst_xsink);
                        rst_xsink.clear();
                        return nullptr;
                    }
                    if (poll_rv == 0) {
                        // the response waits for its source, not for its client, which a verdict reached while it
                        // waited for the client ends all the same (qore#7280)
                        if (endClientWait(*session)) {
                            endForRate(*session, xsink);
                            return nullptr;
                        }
                        // Stream not ready: register fd with event loop and
                        // retry reading on next continuePoll() call.
                        std::vector<std::pair<int, int>> extra_fds{{stream_fd, SOCK_POLLIN}};
                        return getSocketPollInfoHash(xsink, 0, extra_fds);
                    }

                    // Stream FD is readable — do non-blocking read
                    SimpleRefHolder<BinaryNode> chunk(new BinaryNode);
                    chunk->preallocate(chunk_size);
                    int64 count = input_stream->readNonBlock(
                        const_cast<void*>(chunk->getPtr()), chunk_size, xsink);
                    if (*xsink) {
                        // Send RST_STREAM to notify client of the error
                        ExceptionSink rst_xsink;
                        qore_socket_object_private(sock).resetHttp2StreamAsync(stream_id, NGHTTP2_INTERNAL_ERROR, &rst_xsink);
                        rst_xsink.clear();
                        return nullptr;
                    }
                    if (count == 0) {
                        // poll said readable but read returned 0 → EOF
                        eof = true;
                        continue;
                    }
                    chunk->setSize(count);
                    current_chunk = chunk.release();
                } else {
                    // Non-pollable (memory) streams - read() never blocks
                    current_chunk = input_stream->readHelper(chunk_size, xsink);
                    if (*xsink) {
                        // Send RST_STREAM to notify client of the error
                        ExceptionSink rst_xsink;
                        qore_socket_object_private(sock).resetHttp2StreamAsync(stream_id, NGHTTP2_INTERNAL_ERROR, &rst_xsink);
                        rst_xsink.clear();
                        return nullptr;
                    }
                    if (!current_chunk) {
                        eof = true;
                        continue;
                    }
                }

                printd(5, "SocketHttp2SendStreamingResponsePollOperation::continuePoll() "
                    "read chunk size=%zu\n", current_chunk->size());
                ss_state = SS_SEND_CHUNK;
                continue;
            }

            case SS_SEND_CHUNK: {
                size_t chunk_bytes = current_chunk->size();
                // Send the chunk as HTTP/2 DATA frames (not end_stream)
                int rv = session->sendStreamData(stream_id, current_chunk->getPtr(),
                    chunk_bytes, false, xsink);
                if (*xsink) return nullptr;
                if (rv != 0) {
                    xsink->raiseException("HTTP2-ERROR", "failed to send stream data");
                    return nullptr;
                }
                bytes_sent += (int64_t)chunk_bytes;
                current_chunk = nullptr;
                ss_state = SS_FLUSH;
                continue;
            }

            case SS_FLUSH: {
                // Flush pending data to socket
                int rv = http2_flush_with_input(*session, xsink);
                if (*xsink) return nullptr;

                // the data waits for the client to read the connection (qore#7280)
                if (rv > 0) {
                    return waitForClient(getSocketPollInfoHash(xsink, rv), *session, xsink);
                }

                if (session->hasPendingData()) {
                    return waitForClient(getSocketPollInfoHash(xsink, SOCK_POLLOUT), *session, xsink);
                }

                if (session->wantWrite()) {
                    continue;
                }

                // Check if the flow control window is exhausted.  If so, we
                // need to receive a WINDOW_UPDATE from the client before we can
                // send more data or declare completion.
                //
                // getStreamRemoteWindowSize() returns -1 when the stream no
                // longer exists (already closed after END_STREAM was sent and
                // acknowledged).  A negative value does NOT mean the window is
                // exhausted — it means the stream is gone, so we must NOT
                // enter SS_RECV_WINDOW (which would loop forever waiting for a
                // WINDOW_UPDATE that will never arrive).
                {
                    int32_t stream_window = session->getStreamRemoteWindowSize(stream_id);
                    int32_t conn_window = session->getStreamRemoteWindowSize(0);
                    if ((stream_window >= 0 && stream_window == 0) || conn_window == 0) {
                        ss_state = SS_RECV_WINDOW;
                        // the data waits for the client's credit (qore#7280)
                        return waitForClient(getSocketPollInfoHash(xsink, SOCK_POLLIN), *session, xsink);
                    }
                }

                if (eof) {
                    // All done
                    ss_state = SS_DONE;
                    clear_non_block();
                    return nullptr;
                }

                // More data to read
                ss_state = SS_READ_CHUNK;
                continue;
            }

            case SS_RECV_WINDOW: {
                // Read incoming data from client (WINDOW_UPDATE, PING, etc.)
                // to update flow control windows so we can continue sending.
                int events;
                int rv = session->receiveData(0, xsink, &events);
                if (*xsink) return nullptr;
                if (events) {
                    // Would block - poll for read; the data waits for the client's credit (qore#7280)
                    return waitForClient(getSocketPollInfoHash(xsink, events), *session, xsink);
                }
                if (rv == 1) {
                    // Peer closed connection during streaming response
                    clear_non_block();
                    ss_state = SS_DONE;
                    return nullptr;
                }
                // Data received - WINDOW_UPDATE may have been processed.
                // Try to flush buffered data now that the window may be open.
                ss_state = SS_FLUSH;
                continue;
            }

            case SS_DONE:
                clear_non_block();
                return nullptr;

            default:
                xsink->raiseException("HTTP2-ERROR", "unexpected streaming state: %d", ss_state);
                return nullptr;
        }
    }
}

// HTTP/2 Flush Poll Operation implementation

SocketHttp2FlushPollOperation::SocketHttp2FlushPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock, bool defer_init, bool submit_ping, bool missing_h2_ok)
        : SocketPollSocketOperationBase(sock), submit_ping(submit_ping), missing_h2_ok(missing_h2_ok) {
    init(xsink, defer_init);
}

void SocketHttp2FlushPollOperation::init(ExceptionSink* xsink, bool defer_init) {
    controller_deferred_init = defer_init;
    controller_deferred_tid = defer_init ? q_gettid() : -1;
    if (defer_init) {
        return;
    }

    AutoLocker al(sock->priv->m);
    initLocked(xsink);
}

int SocketHttp2FlushPollOperation::initLocked(ExceptionSink* xsink) {
    assert(sock->priv->m.trylock());
    if (initialized) {
        return 0;
    }
    initialized = true;

    if (sock->priv->checkOpen(xsink)) {
        return -1;
    }
    h2_session = sock->priv->socket->priv->h2_session;
    if (!h2_session) {
        if (missing_h2_ok) {
            h2f_state = H2F_DONE;
            return 0;
        }
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 session no longer available");
        return -1;
    }

    if (controller_deferred_init && (sock->priv->non_block_flags || sock->priv->non_block_accept_count > 0)) {
        // Nested flush while a legacy public poll operation owns non-blocking
        // mode.  The fd is already non-blocking; do not claim or clear the
        // parent's non-block flag.
        return sock->priv->checkAsyncSequenceAllowedForTid(xsink, NB_ALL, controller_deferred_tid);
    }

    int rc = controller_deferred_init
        ? sock->priv->setNonBlockFromAsyncController(xsink, NB_ALL, controller_deferred_tid)
        : sock->priv->setNonBlock(xsink);
    if (rc) {
        return -1;
    }
    set_non_block = true;
    return 0;
}

QoreHashNode* SocketHttp2FlushPollOperation::continuePoll(ExceptionSink* xsink) {
    auto clear_non_block = [&]() {
        qore_socket_poll_claim::release(this);
    };

    if (!initialized) {
        AutoLocker al(sock->priv->m);
        if (initLocked(xsink)) {
            return nullptr;
        }
    }
    if (h2f_state == H2F_DONE) {
        return nullptr;
    }

    {
        AutoLocker al(sock->priv->m);
        if (!sock->priv->socket->priv->isOpen()) {
            xsink->raiseException("HTTP2-ERROR", "socket closed during poll operation");
            return nullptr;
        }
    }

    Http2Session* session = h2_session.get();
    if (!session) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 session no longer available");
        return nullptr;
    }

    if (submit_ping && !ping_submitted) {
        int rv = session->submitPing(nullptr, xsink);
        if (rv < 0 || *xsink) {
            return nullptr;
        }
        ping_submitted = true;
    }

    while (true) {
        switch (h2f_state) {
            case H2F_FLUSHING: {
                int rv = http2_flush_with_input(*session, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (rv < 0) {
                    return nullptr;
                }
                if (rv > 0) {
                    return getSocketPollInfoHash(xsink, rv);
                }

                if (session->hasPendingData()) {
                    return getSocketPollInfoHash(xsink, SOCK_POLLOUT);
                }

                if (session->wantWrite()) {
                    continue;
                }

                // @c session_want_write returns 0 AND our send_buffer is
                // empty — but a streaming response's data provider may still
                // have bytes queued that nghttp2 hasn't generated a DATA frame
                // for because the connection-level flow-control window is
                // exhausted.  In that case the only way forward is to drain
                // the read side, so peer WINDOW_UPDATE frames re-open the
                // window and let the next @c session_mem_send pull from the
                // data provider.
                //
                // This is the real-world case exposed by
                // Http2.qtest::testHttp2RstStreamDuringInputStreamStreaming:
                // peer RSTs a streaming response mid-flight, consuming 65535
                // bytes of connection window.  A fresh response on another
                // stream can send HEADERS but stays flow-control-blocked on
                // DATA until the peer credits the window back.  Without this
                // read-drain the caller deadlocks on flush.
                if (session->hasUnsentStreamData()) {
                    int events;
                    int recv_rv = session->receiveData(0, xsink, &events);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (recv_rv == 1) {
                        // Peer closed — we can't complete the flush, but
                        // terminate cleanly instead of spinning.
                        h2f_state = H2F_DONE;
                        clear_non_block();
                        return nullptr;
                    }
                    if (events) {
                        return getSocketPollInfoHash(xsink, events);
                    }
                    // Processed incoming data (WINDOW_UPDATE, trailers, etc.);
                    // loop back to re-attempt sendPendingData.
                    continue;
                }

                // All pending data flushed and no streams have queued data.
                h2f_state = H2F_DONE;
                clear_non_block();
                return nullptr;
            }

            default:
                xsink->raiseException("HTTP2-ERROR", "unexpected flush state: %d", h2f_state);
                return nullptr;
        }
    }
}

// HTTP/2 Client Multiplex Poll Operation implementation

SocketHttp2ClientMultiplexPollOperation::SocketHttp2ClientMultiplexPollOperation(ExceptionSink* xsink,
        QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock) {
    AutoLocker al(sock->priv->m);

    // Check if socket is open and valid
    if (sock->priv->checkOpen(xsink)) {
        return;
    }

    // Set non-blocking mode
    if (sock->priv->setNonBlock(xsink)) {
        return;
    }
    set_non_block = true;

    // Check if there's already an HTTP/2 session stored in the socket (from a previous request)
    bool reused_session = false;
    if (sock->priv->socket->priv->h2_session) {
        // Reuse existing session (socket owns it)
        h2_session = sock->priv->socket->priv->h2_session;
        // Update max body size limit in case it changed since session was created
        h2_session->setMaxRequestBodySize(
            sock->priv->socket->priv->max_http2_body_size.load(std::memory_order_relaxed));
        reused_session = true;
    } else {
        // Initialize new HTTP/2 client session and store it on the socket
        if (initSession(xsink)) {
            qore_socket_poll_claim::releaseLocked(this);
            return;
        }
    }

    // Set up stream completion callback to queue responses
    // Capture callback_guard by value (shared_ptr copy) to ensure it outlives this object.
    // The mutex in the guard ensures no TOCTOU race between checking the destroyed flag
    // and using 'this' - both happen while holding the mutex.
    auto guard = callback_guard;
    h2_session->setStreamCompleteCallback(
        [this, guard](int32_t stream_id, Http2StreamInfo* stream, ExceptionSink* xsink) {
            // Lock mutex and check if poll operation is being destroyed
            // The lock ensures we don't race with the destructor
            std::lock_guard<std::mutex> lg(guard->mutex);
            if (guard->destroyed) {
                printd(5, "onStreamComplete: poll operation destroyed, ignoring callback\n");
                return;
            }
            this->onStreamComplete(stream_id, stream, xsink);
        });

    // Set initial state based on whether we reused a session
    if (reused_session) {
        // Session already established - go directly to reading frames
        h2_state = H2C_READING;
    } else {
        // New session - need to exchange connection preface
        h2_state = H2C_SEND_PREFACE;
    }
}

SocketHttp2ClientMultiplexPollOperation::~SocketHttp2ClientMultiplexPollOperation() {
    printd(5, "~SocketHttp2ClientMultiplexPollOperation() starting\n");

    // Set destroyed flag while holding the mutex.
    // This ensures any in-flight callback completes before we proceed, and any
    // callback that starts after this will see destroyed=true and return early.
    // The mutex eliminates the TOCTOU race between flag check and 'this' usage.
    {
        std::lock_guard<std::mutex> lg(callback_guard->mutex);
        callback_guard->destroyed = true;
    }

    // Clear stream completion callback - session is guaranteed valid via shared_ptr
    if (h2_session) {
        printd(5, "~SocketHttp2ClientMultiplexPollOperation() clearing callback\n");
        h2_session->clearStreamCompleteCallback();
        printd(5, "~SocketHttp2ClientMultiplexPollOperation() callback cleared\n");
    }

    // Deref any queued responses
    printd(5, "~SocketHttp2ClientMultiplexPollOperation() getting lock for responses\n");
    if (q_env_is_set("QORE_HTTP2_DEBUG")) {
        fprintf(stderr, "HTTP2 DEBUG: ~SocketHttp2ClientMultiplexPollOperation() getting lock for responses\n");
        fflush(stderr);
    }
    AutoLocker al(response_lock);
    printd(5, "~SocketHttp2ClientMultiplexPollOperation() derefing %zu responses\n", completed_responses.size());
    if (q_env_is_set("QORE_HTTP2_DEBUG")) {
        fprintf(stderr, "HTTP2 DEBUG: ~SocketHttp2ClientMultiplexPollOperation() derefing %zu responses\n",
            completed_responses.size());
        fflush(stderr);
    }
    for (QoreHashNode* h : completed_responses) {
        h->deref(nullptr);
    }
    completed_responses.clear();
    printd(5, "~SocketHttp2ClientMultiplexPollOperation() done\n");
}

int SocketHttp2ClientMultiplexPollOperation::initSession(ExceptionSink* xsink) {
    // Determine scheme from socket state (secure = https, otherwise http)
    const char* scheme = sock->priv->socket->priv->ssl ? "https" : "http";

    // Create client-side HTTP/2 session using the underlying QoreSocket's priv
    h2_session = Http2Session::createClient(sock->priv->socket->priv, xsink, scheme);
    if (!h2_session) {
        return -1;
    }
    // Propagate max request body size limit to the HTTP/2 session
    int64 max_http2_body_size = sock->priv->socket->priv->max_http2_body_size.load(std::memory_order_relaxed);
    if (max_http2_body_size > 0) {
        h2_session->setMaxRequestBodySize(max_http2_body_size);
    }
    // Store session on socket for shared access
    sock->priv->socket->priv->h2_session = h2_session;
    return 0;
}

void SocketHttp2ClientMultiplexPollOperation::takeResponseHeaderEvents(
        const std::unordered_set<int32_t>& stream_ids, std::vector<Http2ResponseHeaderEvent>& out) {
    if (h2_session) {
        h2_session->takeResponseHeaderEvents(stream_ids, out);
    }
}

//! Returns the response headers of an extended CONNECT tunnel as delivered for the tunnel's response header
/** The first value of each header is given (see SocketHttp2ClientMultiplexPollOperation::continuePoll())
*/
static QoreHashNode* h2_connect_response_headers(const Http2StreamInfo& stream, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> hdrs(new QoreHashNode(autoTypeInfo), xsink);
    for (auto& [k, vals] : stream.headers) {
        if (!vals.empty()) {
            // obs-text is given in ISO-8859-1 (qore#6554)
            hdrs->setKeyValue(k.c_str(), qore_http_field_value_string(vals[0].data(), vals[0].size()), xsink);
        }
    }
    return hdrs.release();
}

void SocketHttp2ClientMultiplexPollOperation::queueStreamingUndelivered(int32_t stream_id, ExceptionSink* xsink) {
    assert(h2_session);
    std::unique_ptr<Http2StreamInfo> hdr_stream;
    std::vector<char> body;
    if (!h2_session->takeStreamingUndelivered(stream_id, hdr_stream, body)) {
        return;
    }
    // the outputs are made before they are queued, so that they are queued together and in order
    ReferenceHolder<QoreHashNode> hdr_resp(xsink);
    if (hdr_stream) {
        // a headers-only event, as made by the read pass (see continuePoll())
        hdr_resp = new QoreHashNode(autoTypeInfo);
        hdr_resp->setKeyValue("stream_id", (int64)stream_id, xsink);
        hdr_resp->setKeyValue("status_code", (int64)hdr_stream->status_code, xsink);
        if (!hdr_stream->headers.empty()) {
            hdr_resp->setKeyValue("headers", hdr_stream->is_connect
                ? h2_connect_response_headers(*hdr_stream, xsink)
                : httpMultiHeadersToQoreHash(hdr_stream->headers), xsink);
        }
    }
    ReferenceHolder<QoreHashNode> body_resp(xsink);
    if (!body.empty()) {
        // intermediate data, as delivered by the read pass: no end_stream
        SimpleRefHolder<BinaryNode> b(new BinaryNode);
        b->append(body.data(), body.size());
        body_resp = new QoreHashNode(autoTypeInfo);
        body_resp->setKeyValue("stream_id", (int64)stream_id, xsink);
        body_resp->setKeyValue("body", b.release(), xsink);
    }
    if (*xsink) {
        return;
    }
    AutoLocker al(response_lock);
    // a reference is released only once the queue has taken it (push_back() changes nothing if it throws)
    if (hdr_resp) {
        completed_responses.push_back(*hdr_resp);
        hdr_resp.release();
    }
    if (body_resp) {
        completed_responses.push_back(*body_resp);
        body_resp.release();
    }
}

void SocketHttp2ClientMultiplexPollOperation::onStreamComplete(int32_t stream_id, Http2StreamInfo* stream,
        ExceptionSink* xsink) {
    // Build response hash from stream info
    ReferenceHolder<QoreHashNode> response(new QoreHashNode(autoTypeInfo), xsink);

    // the stream was failed by its consumer (issue #5859): its response is that error
    if (!stream->fail_err.empty()) {
        response->setKeyValue("err", new QoreStringNode(stream->fail_err), xsink);
        response->setKeyValue("desc", new QoreStringNode(stream->fail_desc), xsink);
        response->setKeyValue("stream_id", stream_id, xsink);
        response->setKeyValue("end_stream", true, xsink);
        {
            AutoLocker al(response_lock);
            completed_responses.push_back(response.release());
        }
        return;
    }

    // the stream was canceled because its response body exceeded the maximum response body size
    if (stream->body_too_large) {
        QoreStringNode* desc = new QoreStringNode;
        desc->sprintf("the HTTP/2 response body of stream %d exceeds the maximum response body size of %lld bytes",
            stream_id, (long long)stream->max_body_size);
        response->setKeyValue("err", new QoreStringNode("HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE"), xsink);
        response->setKeyValue("desc", desc, xsink);
        response->setKeyValue("stream_id", stream_id, xsink);
        response->setKeyValue("end_stream", true, xsink);
        {
            AutoLocker al(response_lock);
            completed_responses.push_back(response.release());
        }
        return;
    }

    // a streaming response that the peer reset before its END_STREAM gets what it received before the reset, ahead
    // of the error below: the reset closes the stream in the read that received it, before the read pass delivers
    // the stream's header and data (see continuePoll()), and the record of the closed stream, which holds them, is
    // removed then; a stream that the peer refused was not processed (qore#8130)
    // an extended CONNECT tunnel that is completed here has not been dispatched; its record is kept, but the read
    // pass would deliver its header and data after the error below, which ends the tunnel's action, and the tunnel's
    // end a second time: they are queued before the error, also for a tunnel that a GOAWAY excluded after its
    // response header and data, which the reader of a tunnel dispatched before gets as well (qore#8139)
    if (stream->state == Http2StreamState::Closed && !stream->end_stream_received
            && (stream->is_connect || (stream->streaming && stream->error_code != NGHTTP2_REFUSED_STREAM))) {
        queueStreamingUndelivered(stream_id, xsink);
    }

    // If the stream was reset by the peer (RST_STREAM with non-zero error
    // code), surface it as an err/desc pair so the conn_mgr response path
    // (send_internal_conn_mgr) raises a proper exception instead of letting
    // the partial body bubble up as a successful short response (observed as
    // FUTURE-TIMEOUT with a Content-Length mismatch, because the H1 body
    // reader would otherwise spin waiting for the declared byte count).
    // A stream that the peer closed with RST_STREAM(NO_ERROR) before its END_STREAM is reset as well (issue #8101);
    // see Http2Session::getStreamEndError()
    {
        std::string err, desc;
        if (Http2Session::getStreamEndError(*stream, err, desc)) {
            response->setKeyValue("err", new QoreStringNode(err), xsink);
            response->setKeyValue("desc", new QoreStringNode(desc), xsink);
            response->setKeyValue("stream_id", stream_id, xsink);
            // Also mark the stream as ended so the waiter stops polling.
            response->setKeyValue("end_stream", true, xsink);
            {
                AutoLocker al(response_lock);
                completed_responses.push_back(response.release());
            }
            return;
        }
    }

    response->setKeyValue("stream_id", stream_id, xsink);
    response->setKeyValue("status_code", stream->status_code, xsink);

    // Convert headers map to Qore hash (handle duplicate headers per RFC 7540)
    if (!stream->headers.empty()) {
        response->setKeyValue("headers", httpMultiHeadersToQoreHash(stream->headers), xsink);
    }

    // Convert body vector to Qore binary or string based on content-type
    if (!stream->body.empty()) {
        // compressed bodies stay binary until the upstream decompression layer in send_internal_conn_mgr /
        // process_binary_body decodes them; the bytes of a compressed body are not text
        bool has_content_encoding = false;
        {
            auto ce_it = stream->headers.find("content-encoding");
            if (ce_it != stream->headers.end() && !ce_it->second.empty()) {
                const std::string& ce = ce_it->second.back();
                // "identity" means no encoding — treat as uncompressed
                if (!ce.empty() && strcasecmp(ce.c_str(), "identity") != 0) {
                    has_content_encoding = true;
                }
            }
        }

        // text is decoded by the rules shared by all HTTP clients; see qore_get_http_body_charset()
        // the body of a streaming stream is only what remains after the chunks already delivered, which cannot be
        // decoded on its own, as the encoding depends on the start of the body: it stays binary for the consumer,
        // which decodes the whole body
        QoreHttpBodyCharset charset;
        if (!has_content_encoding && !stream->streaming
                && sock->priv->socket->priv->http_decode_body.load(std::memory_order_relaxed)) {
            // a response without a Content-Type is examined to tell text from binary data
            auto ct_it = stream->headers.find("content-type");
            const char* ct = ct_it != stream->headers.end() && !ct_it->second.empty()
                ? ct_it->second.back().c_str() : nullptr;
            charset = qore_get_http_body_charset(ct, stream->body.data(), stream->body.size(),
                sock->priv->socket->priv->http_assumed_encoding.load(std::memory_order_relaxed));
        }
        if (charset.enc) {
            auto ct_it = stream->headers.find("content-type");
            // a body that is not valid in its encoding is an error of the stream, which completes it, as the other
            // errors of a stream are (qore#6554)
            ExceptionSink body_xsink;
            QoreStringNode* body = qore_http_response_body_string(ct_it != stream->headers.end()
                && !ct_it->second.empty() ? ct_it->second.back().c_str() : nullptr, charset, stream->body.data(),
                stream->body.size(), &body_xsink);
            if (!body) {
                QoreValue err = body_xsink.getExceptionErr();
                QoreValue desc = body_xsink.getExceptionDesc();
                ReferenceHolder<QoreHashNode> err_response(new QoreHashNode(autoTypeInfo), xsink);
                err_response->setKeyValue("err", err.refSelf(), xsink);
                err_response->setKeyValue("desc", desc.refSelf(), xsink);
                err_response->setKeyValue("stream_id", stream_id, xsink);
                err_response->setKeyValue("end_stream", true, xsink);
                body_xsink.clear();
                AutoLocker al(response_lock);
                completed_responses.push_back(err_response.release());
                return;
            }
            response->setKeyValue("body", body, xsink);
        } else {
            SimpleRefHolder<BinaryNode> body(new BinaryNode);
            body->append(stream->body.data(), stream->body.size());
            response->setKeyValue("body", body.release(), xsink);
        }
    }

    // Include trailers if present
    if (!stream->trailers.empty()) {
        response->setKeyValue("trailers", httpMultiHeadersToQoreHash(stream->trailers, true), xsink);
    }

    // Mark that the stream has ended (END_STREAM was received)
    response->setKeyValue("end_stream", true, xsink);

    // Queue the response
    {
        AutoLocker al(response_lock);
        completed_responses.push_back(response.release());
    }
}

QoreHashNode* SocketHttp2ClientMultiplexPollOperation::continuePoll(ExceptionSink* xsink) {
    ASYNC_IO_TRACE("H2Mux::continuePoll() acquiring lock...\n");
    // set_non_block is read under the socket lock: an abort() on another thread clears it under that lock
    // (abortLocked(); issue #7699); only the paths that end the operation call this
    auto clear_non_block = [&]() {
        AutoLocker al(sock->priv->m);
        if (set_non_block) {
            set_non_block = false;
            sock->priv->clearNonBlock();
        }
    };

    // after the peer's GOAWAY the connection ends only when the session is done (RFC 9113 section 6.8): nghttp2
    // still answers the streams the peer accepted, up to its last stream ID, closes the others with REFUSED_STREAM,
    // and then wants to neither read nor write; ending the connection on the GOAWAY itself failed every request
    // still in progress on it, including those the peer was answering
    auto goaway_done = [&]() -> bool {
        return h2_session->isGoawayReceived() && !h2_session->wantRead() && !h2_session->wantWrite();
    };

    // Check if the socket was closed by another thread (e.g., connection
    // close during h2c probe timeout).  Without this check, subsequent
    // operations (brecv, send) would hit an assertion failure on the
    // invalid socket fd.
    {
        AutoLocker al(sock->priv->m);
        ASYNC_IO_TRACE("H2Mux::continuePoll() lock acquired\n");
        if (!sock->priv->socket->priv->isOpen() || !sock->priv->socket->priv->h2_session) {
            xsink->raiseException("HTTP2-ERROR", "socket closed during poll operation");
            return nullptr;
        }
    }

    while (true) {
        switch (h2_state.load(std::memory_order_acquire)) {
            case H2C_SEND_PREFACE: {
                // Send client connection preface (SETTINGS frame)
                int rv = h2_session->sendConnectionPrefaceNonBlocking(xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (rv < 0) {
                    return nullptr;
                }
                if (rv == SOCK_POLLIN || rv == SOCK_POLLOUT) {
                    return getSocketPollInfoHash(xsink, rv);
                }
                if (!advanceState(H2C_SEND_PREFACE, H2C_RECV_PREFACE)) {
                    // an abort() on another thread closed the operation: the CLOSED case ends it
                    continue;
                }
                // Fall through to receive preface
            }

            case H2C_RECV_PREFACE:
            case H2C_READING: {
                // Drive both halves of the connection on each pass. A full output socket can
                // coexist with a readable response on this or another stream.
                int write_events = 0;
                if (h2_session->wantWrite() || h2_session->hasPendingData()) {
                    write_events = h2_session->sendPendingData(0, xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                }
                int read_events = SOCK_POLLIN;
                int rv = h2_session->receiveData(0, xsink, &read_events);
                if (*xsink) {
                    return nullptr;
                }
                if (rv == 1) {
                    // Connection closed by peer
                    peer_closed = true;
                    h2_state = H2C_CLOSED;
                    clear_non_block();
                    return nullptr;
                }
                // output whose TLS write waited for a TLS read (SOCK_POLLIN: the read of a partial TLS record had to
                // be retried first) is written again now that the read has run: the pass waits only for the socket
                // to be readable otherwise, and nothing may come, as when the output is the window update that the
                // peer waits for (qore#8058)
                if (write_events == SOCK_POLLIN) {
                    write_events = h2_session->sendPendingData(0, xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                }
                // Check for CONNECT streams that received response headers
                // but no END_STREAM (RFC 8441: server accepts the tunnel with
                // 200 OK, then stream stays open for bidirectional data).
                // Deliver headers as output so the caller knows the CONNECT
                // was accepted — without this, streaming CONNECT responses
                // would never be visible to getOutput().
                // NOTE: only a CONNECT stream is taken here: a stream marked dispatched is not completed by
                // markStreamComplete(), so a normal response taken for a CONNECT response would never be delivered
                // (issue #8105)
                {
                    std::unique_ptr<Http2StreamInfo> hdr_stream = h2_session->takeHeadersReadyConnectStreamCopy();
                    if (hdr_stream) {
                        assert(hdr_stream->is_connect);
                        ReferenceHolder<QoreHashNode> resp(new QoreHashNode(autoTypeInfo), xsink);
                        resp->setKeyValue("stream_id", (int64)hdr_stream->stream_id, xsink);
                        resp->setKeyValue("status_code", (int64)hdr_stream->status_code, xsink);
                        // Copy response headers
                        if (!hdr_stream->headers.empty()) {
                            resp->setKeyValue("headers", h2_connect_response_headers(*hdr_stream, xsink), xsink);
                        }
                        // NOT end_stream — the CONNECT tunnel is still open
                        // Mark the stream as streaming for subsequent data delivery
                        h2_session->setStreamStreaming(hdr_stream->stream_id);
                        {
                            AutoLocker rl(response_lock);
                            completed_responses.push_back(resp.release());
                        }
                        continue;
                    }
                }

                // Non-CONNECT streaming streams need a headers-only event dispatched
                // BEFORE the first intermediate body fragment, so downstream consumers
                // (ds_get_recv, send_internal_conn_mgr's per-chunk recv_callback, SSE
                // parsers) see status_code + Content-Type before any body bytes.  The
                // CONNECT handshake path above handles CONNECT streams via
                // takeHeadersReadyConnectStreamCopy (which flips `dispatched`); non-CONNECT
                // streaming streams use a separate flag (`headers_streamed`) so
                // markStreamComplete still fires on END_STREAM to deliver the
                // terminal event with trailers.
                //
                // Without this split, small responses where the server ships HEADERS
                // in one frame and DATA+END_STREAM in a later frame leak the first
                // DATA chunk into recv_callback before the header callback has
                // recorded content-type — ds_get_recv then throws
                // DESERIALIZATION-ERROR with ct=null (see Qorus issue-1704.qtest).
                while (std::unique_ptr<Http2StreamInfo> hdr_stream =
                        h2_session->takeStreamingHeadersReadyCopy()) {
                    ReferenceHolder<QoreHashNode> resp(new QoreHashNode(autoTypeInfo), xsink);
                    resp->setKeyValue("stream_id", (int64)hdr_stream->stream_id, xsink);
                    resp->setKeyValue("status_code", (int64)hdr_stream->status_code, xsink);
                    if (!hdr_stream->headers.empty()) {
                        resp->setKeyValue("headers",
                            httpMultiHeadersToQoreHash(hdr_stream->headers), xsink);
                    }
                    // Intentionally NOT setting end_stream — the stream is still open,
                    // body chunks and end marker will follow via subsequent events.
                    {
                        AutoLocker rl(response_lock);
                        completed_responses.push_back(resp.release());
                    }
                }

                // Check for intermediate body data on streaming streams.
                // Batch limit prevents monopolizing the poll loop when many streams
                // have data; remaining data will be picked up on the next poll cycle.
                {
                    int32_t streaming_id = 0;
                    int batch = 0;
                    static const int MAX_STREAMING_BATCH = 16;
                    const int max_batch = qore_http2_client_streaming_batch(MAX_STREAMING_BATCH);
#ifdef DEBUG
                    // a test can hold the data of streaming responses in the session
                    // the read pass's decision, made once per pass (see dbgSetOutputsHeld())
                    const bool held = dbg_outputs_held;
#else
                    const bool held = false;
#endif
                    while (!held && batch < max_batch
                            && h2_session->hasStreamingData(streaming_id)) {
                        // Take body data from the streaming stream
                        // delivered through the stream's action, whose Channel or Queue reports the consumption (issue #5820)
                        BinaryNode* body = h2_session->takeStreamData(streaming_id, 0, xsink, false);
                        if (*xsink) {
                            return nullptr;
                        }
                        if (!body) {
                            break;
                        }
                        // Create a partial response with just the body
                        ReferenceHolder<QoreHashNode> partial(new QoreHashNode(autoTypeInfo), xsink);
                        partial->setKeyValue("stream_id", streaming_id, xsink);
                        if (*xsink) {
                            return nullptr;
                        }
                        partial->setKeyValue("body", body, xsink);
                        if (*xsink) {
                            return nullptr;
                        }
                        // No end_stream flag - this is intermediate data
                        {
                            AutoLocker rl(response_lock);
                            completed_responses.push_back(partial.release());
                        }
                        ++batch;
                    }
#ifdef DEBUG
                    // a test waits until a pass left no data in the session
                    if (!held) {
                        QoreHttpClientDrainDebug::get().recordStreamingLeft(h2_session->dbgStreamingDataCount());
                    }
#endif
                }

                // Surface peer END_STREAM for dispatched streaming streams (RFC 8441
                // extended-CONNECT tunnels and other dispatched streaming responses).
                // markStreamComplete() returns early for these without invoking the
                // per-stream completion callback, so without this drain the multiplex
                // op never produces an `end_stream=true` output and async-API consumers
                // (ChannelAction → readHttp2StreamData) wait on their deadline instead
                // of detecting closure.  Runs after the body drain so the body chunks
                // are delivered before the end marker.
                {
                    int32_t end_id = 0;
                    QoreHashNode* trailers_raw = nullptr;
                    std::string end_err, end_desc;
                    while (h2_session->takeStreamingEndStream(end_id, &trailers_raw, end_err, end_desc)) {
                        // Wrap trailers immediately so a `new` bad_alloc or any
                        // setKeyValue throw between takeStreamingEndStream and
                        // resp->setKeyValue("trailers", ...) doesn't leak it.
                        ReferenceHolder<QoreHashNode> trailers(trailers_raw, xsink);
                        trailers_raw = nullptr;
                        ReferenceHolder<QoreHashNode> resp(new QoreHashNode(autoTypeInfo), xsink);
                        resp->setKeyValue("stream_id", end_id, xsink);
                        resp->setKeyValue("end_stream", true, xsink);
                        // a tunnel that the peer reset, or that a GOAWAY excluded, ends with its error, which its
                        // action gets instead of the end of the stream (issue #8105)
                        if (!end_err.empty()) {
                            resp->setKeyValue("err", new QoreStringNode(end_err), xsink);
                            resp->setKeyValue("desc", new QoreStringNode(end_desc), xsink);
                        }
                        if (*trailers) {
                            resp->setKeyValue("trailers", trailers.release(), xsink);
                        }
                        if (*xsink) {
                            return nullptr;
                        }
                        AutoLocker rl(response_lock);
                        completed_responses.push_back(resp.release());
                    }
                }

                // No completed streams yet - check if we're past the preface stage
                // the state is changed only once, after the preface: a pass in the READING state does no
                // compare-and-exchange
                if (h2_state.load(std::memory_order_relaxed) == H2C_RECV_PREFACE) {
                    advanceState(H2C_RECV_PREFACE, H2C_READING);
                }

                if (goaway_done()) {
                    h2_state = H2C_CLOSED;
                    clear_non_block();
                    return nullptr;
                }

                // Poll for more data (and write if we have pending data)
                int events = (read_events ? read_events : SOCK_POLLIN) | write_events;
                if (!write_events && (h2_session->wantWrite() || h2_session->hasPendingData())) {
                    events |= SOCK_POLLOUT;
                }
                return getSocketPollInfoHash(xsink, events);
            }

            case H2C_CLOSED:
                clear_non_block();
                return nullptr;

            default:
                xsink->raiseException("HTTP2-ERROR", "unexpected client multiplex state: %d",
                    h2_state.load(std::memory_order_acquire));
                return nullptr;
        }
    }
}

SocketRecvFromPollOperation::SocketRecvFromPollOperation(ExceptionSink* xsink, size_t max_size,
        QoreSocketObject* sock) : SocketPollSocketOperationBase(sock), max_size(max_size), output(nullptr) {
    AutoLocker al(sock->priv->m);

    // throw an exception and exit if the object is no longer open or valid
    if (sock->priv->checkOpen(xsink)) {
        return;
    }

    if (!sock->priv->setNonBlock(xsink)) {
        poll_state.reset(sock->priv->socket->startRecvFrom(xsink, max_size));
        if (!poll_state) {
            sock->priv->clearNonBlock();
        } else {
            set_non_block = true;
        }
    }
}

QoreHashNode* SocketRecvFromPollOperation::continuePoll(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);

    // throw an exception and exit if the object is no longer open or valid
    if (sock->priv->checkOpen(xsink)) {
        return nullptr;
    }

    if (!poll_state) {
        return nullptr;
    }

    // see if we are able to continue
    int rc = poll_state->continuePoll(xsink);
    if (*xsink || !rc) {
        if (!*xsink) {
            // get output (hash with data + address info)
            output = poll_state->takeOutput().get<QoreHashNode>();
            received = true;
        }
        // release the AbstractPollState value
        poll_state.reset();
        qore_socket_poll_claim::releaseLocked(this);
        return nullptr;
    }
    return getSocketPollInfoHash(xsink, rc);
}

SocketSendToPollOperation::SocketSendToPollOperation(ExceptionSink* xsink, const char* host, int port, int family,
        BinaryNode* data, QoreSocketObject* sock)
        : SocketPollSocketOperationBase(sock), host(host), family(q_get_af(family)), data(data),
        sandbox_manager(qore_socket_ref_policy_sandbox_manager()) {
    AutoLocker al(sock->priv->m);

    // throw an exception and exit if the object is no longer open or valid
    if (sock->priv->checkOpen(xsink)) {
        data->deref();
        this->data = nullptr;
        return;
    }
    if (qore_socket_private::get(*sock->priv->socket)->stype != SOCK_DGRAM) {
        xsink->raiseException("SOCKET-SENDTO-ERROR", "sendto() is only valid for UDP (SOCK_DGRAM) sockets");
        data->deref();
        this->data = nullptr;
        return;
    }

    service = std::to_string(port);
}

SocketSendToPollOperation::~SocketSendToPollOperation() = default;

void SocketSendToPollOperation::cleanup(ExceptionSink* xsink) {
    if (data) {
        data->deref();
        data = nullptr;
    }
    resolver.reset();
    qore_socket_poll_claim::release(this);
    poll_state.reset();
    sock->deref(xsink);
}

void SocketSendToPollOperation::abort(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);
    // Clear send buffer + resolver under priv->m to serialize against the
    // locked section of continuePoll() (which drives poll_state under the
    // same lock).  Note: the pre-lock section of continuePoll() (resolver
    // creation + DNS poll + startSendToPollState) is not yet locked; the
    // residual race there is covered by the follow-up continuePoll
    // writer-side audit.
    if (data) {
        data->deref();
        data = nullptr;
    }
    resolver.reset();
    SocketPollSocketOperationBase::abortLocked(xsink);
}

QoreHashNode* SocketSendToPollOperation::getResolverPollInfo(ExceptionSink* xsink) const {
    std::vector<std::pair<int, int>> extra_fds;
    resolver->getExtraFds(extra_fds);
    QoreHashNode* rv = getSocketPollInfoHash(xsink, 0, extra_fds);
    if (*xsink) {
        return nullptr;
    }
    int poll_timeout_ms = resolver->getPollTimeoutMs();
    rv->setKeyValue("poll_timeout_ms", poll_timeout_ms >= 0 ? poll_timeout_ms : 1, xsink);
    return rv;
}

int SocketSendToPollOperation::startSendToPollState(ExceptionSink* xsink) {
    assert(data);
    const std::vector<SocketResolvedAddrInfo>& addrs = resolver->getAddresses();
    if (addrs.empty()) {
        xsink->raiseException("SOCKET-SENDTO-ERROR", "could not resolve destination address '%s:%s'",
            host.c_str(), service.c_str());
        return -1;
    }

    const SocketResolvedAddrInfo& ai = addrs.front();
    // the destination is checked after resolution, so a name resolving to a blocked network is denied
    if (sandbox_manager && !sandbox_manager->checkNetworkAccess(host.c_str(),
            reinterpret_cast<const struct sockaddr*>(&ai.addr), ai.addrlen, QSEC_NET_UDP, xsink)) {
        return -1;
    }
    memcpy(&dest_addr, &ai.addr, ai.addrlen);
    dest_addr_len = ai.addrlen;
    resolver.reset();

    AutoLocker al(sock->priv->m);
    if (sock->priv->checkOpen(xsink)) {
        return -1;
    }
    if (sock->priv->setNonBlock(xsink)) {
        return -1;
    }

    // startSendTo takes ownership of the BinaryNode reference if it returns a state.
    // the destination was checked above with the policy captured when the operation was created, not with that of the
    // thread that drives it
    AbstractPollState* ps = qore_socket_start_send_to_checked(sock->priv->socket, xsink, data,
        reinterpret_cast<const struct sockaddr*>(&dest_addr), dest_addr_len);
    if (!ps) {
        sock->priv->clearNonBlock();
        return -1;
    }

    poll_state.reset(ps);
    data = nullptr;
    if (*xsink) {
        poll_state.reset();
        sock->priv->clearNonBlock();
        return -1;
    }

    set_non_block = true;
    return 0;
}

QoreHashNode* SocketSendToPollOperation::continuePoll(ExceptionSink* xsink) {
    if (sent) {
        return nullptr;
    }

    if (!poll_state) {
        if (!resolver) {
            resolver = std::make_unique<QoreCaresAddrInfoResolver>(host, service, family, SOCK_DGRAM, 0);
        }

        int rc = resolver->continuePoll(xsink);
        if (*xsink || rc < 0) {
            return nullptr;
        }
        if (rc) {
            return getResolverPollInfo(xsink);
        }
        if (startSendToPollState(xsink)) {
            if (data) {
                data->deref();
                data = nullptr;
            }
            return nullptr;
        }
    }

    {
        AutoLocker al(sock->priv->m);

        // throw an exception and exit if the object is no longer open or valid
        if (sock->priv->checkOpen(xsink)) {
            return nullptr;
        }

        if (!poll_state) {
            return nullptr;
        }

        // see if we are able to continue
        int rc = poll_state->continuePoll(xsink);
        if (*xsink || !rc) {
            // release the AbstractPollState value
            poll_state.reset();
            qore_socket_poll_claim::releaseLocked(this);
            if (!*xsink) {
                sent = true;
            }
            return nullptr;
        }
        return getSocketPollInfoHash(xsink, rc);
    }
    return nullptr;
}

int64 qore_socket_private::getUnacknowledgedBytes(int fd) {
#ifdef DARWIN
    int n = 0;
    socklen_t len = sizeof n;
    return getsockopt(fd, SOL_SOCKET, SO_NWRITE, &n, &len) || n < 0 ? 0 : n;
#elif defined(TIOCOUTQ)
    int n = 0;
    if (::ioctl(fd, TIOCOUTQ, &n) || n <= 0) {
        return 0;
    }
#if defined(__linux__) && defined(TCP_INFO)
    // the count is the difference of the sequence numbers, which includes the FIN of a socket shut down for writing:
    // it is not data, and a peer whose window is 0 can take it (Linux 6.10 or later accepts a bare FIN then)
    struct tcp_info ti;
    socklen_t len = sizeof ti;
    if (!getsockopt(fd, IPPROTO_TCP, TCP_INFO, &ti, &len)
            && (ti.tcpi_state == TCP_FIN_WAIT1 || ti.tcpi_state == TCP_CLOSING || ti.tcpi_state == TCP_LAST_ACK)) {
        --n;
    }
#endif
    return n;
#else
    return 0;
#endif
}
